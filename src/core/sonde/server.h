#pragma once

/// @file server.h
/// @brief Sonde::Server, the embeddable MCP server.

#include <sonde/privateptr.h>
#include <sonde/session.h>
#include <sonde/types.h>

#include <QtCore/QObject>
#include <QtCore/QUrl>
#include <QtNetwork/QHostAddress>

#include <chrono>
#include <memory>

namespace Sonde {

class EventSource;
class ServerPrivate;

/// @brief Which threads the server uses (see Server's constructors).
enum class ServerThreading {
    /// Everything on the server's thread (normally the GUI thread): the default.
    ServerThread = 0,
    /// The transports, sessions and JSON-RPC dispatch on a worker thread called
    /// "sonde-io"; tool handlers and resource readers still on the server's
    /// thread. The protocol keeps answering while the server's thread is busy.
    WorkerThread = 1,
};

/// @brief Whether stall events carry samples of the blocked thread's stack (see
///        Server::setStackSampling(), design 0016).
enum class StackSampling {
    /// No stack samples.
    Off = 0,
    /// While the server listens, a thread of Sonde's samples the stack of a thread that a
    /// StallEventSource watches, while it is blocked, and once a stall has lasted, every
    /// other thread's stack too (design 0061): the default.
    DuringStalls = 1,
    /// As DuringStalls, but only the watched thread: nothing is sent to the other threads
    /// (on Linux, a signal each). Since 1.10.
    MainThread = 2,
};

/// @brief Limits that protect the server against clients that misbehave or
///        try to exhaust its resources. The defaults suit interactive use by
///        one or a few agents; see Server::setLimits().
struct SONDE_CORE_EXPORT ServerLimits
{
    /// @brief Most sessions at once, over all transports. Further HTTP
    ///        initialize requests get 503; further local connections are closed.
    int maxSessions = 32;
    /// @brief Most open HTTP connections (notification streams included);
    ///        further connections get 503 and are closed.
    int maxHttpConnections = 32;
    /// @brief Largest HTTP request body, and longest local-socket message line, in bytes.
    qsizetype maxRequestBytes = qsizetype{ 4 } * 1024 * 1024;
    /// @brief An HTTP request must arrive completely within this time, and an idle
    ///        keep-alive connection is closed after it (408 for a partial request).
    std::chrono::milliseconds requestTimeout{ 30000 };
    /// @brief Most tool calls in flight per session; further calls get a tool error.
    int maxConcurrentToolCalls = 16;
    /// @brief An HTTP session with no notification stream and nothing in flight
    ///        ends after this much inactivity. 0 means sessions never expire (since 1.15;
    ///        before, 0 ended them at once).
    std::chrono::milliseconds sessionIdleTimeout{ 30 * 60 * 1000 };
    /// @brief WorkerThread mode only: a tool call or resource read that the
    ///        server's thread hasn't started within this time fails, with an
    ///        explanation that the thread seems blocked. 0 waits forever. Raise it
    ///        for applications that do long work on their GUI thread on purpose.
    ///        In either mode, also how long a ThreadPort's thread has to start a
    ///        request (design 0174).
    std::chrono::milliseconds guiResponseTimeout{ 5000 };
    /// @brief WorkerThread mode only: a tool call or resource read that the server's
    ///        thread has started, and that hasn't finished when that thread has been
    ///        blocked for this long, is answered by Sonde: an error saying where the
    ///        thread is (design 0058). The call goes on; if it finishes, its result is
    ///        reported in the stalls event that ends the block. 0 waits forever.
    ///        In either mode, also how long a request a ThreadPort's thread has
    ///        started may run before Sonde answers the call, saying that it goes on;
    ///        its result is then dropped (design 0174).
    std::chrono::milliseconds blockedCallTimeout{ 30000 };
    /// @brief How long a client asking to start a session waits for the application's
    ///        approval (see Server::setSessionApproval()) before it is refused. 0 waits
    ///        forever, as for guiResponseTimeout.
    std::chrono::milliseconds approvalTimeout{ 2 * 60 * 1000 };
    /// @brief Most bytes written to one connection that its client hasn't read yet. Above
    ///        it, Sonde reads no more requests from that connection, and drops the
    ///        notifications to it, until the client has read half; then a warning log
    ///        notification says how many were dropped. A response is always written whole.
    ///        0 means no limit. Since 1.15 (design 0074).
    qint64 maxPendingWriteBytes = qint64{ 64 } * 1024 * 1024;
};

/// @brief An embeddable Model Context Protocol server.
///
/// Transports:
///   - **Streamable HTTP** (MCP 2025-03-26 and later) on a QTcpServer. Point an
///     HTTP-capable client at httpUrl().
///   - **Newline-delimited JSON-RPC** on a QLocalServer (Unix domain socket or
///     Windows named pipe). Use sonde-bridge to expose it as a stdio server.
///
/// All tool and resource handlers run on the thread that owns the Server
/// (normally the GUI thread). The Server's API is not thread-safe, except for
/// EventSource::emitEvent().
///
/// @code
/// Sonde::Server mcp;
/// mcp.addTool(definition, [](const QJsonObject &args) { return Sonde::ToolResult::text("hi"); });
/// mcp.listenFromEnvironment();
/// @endcode
class SONDE_CORE_EXPORT Server : public QObject
{
    Q_OBJECT
public:
    /// @brief Creates a server that is not listening yet, with the threading the
    ///        environment asks for: WorkerThread if SONDE_THREADED is 1, else ServerThread.
    explicit Server(QObject *parent = nullptr);
    /// @brief Creates a server that is not listening yet, using @p threading whatever
    ///        SONDE_THREADED says.
    ///
    /// In WorkerThread mode tool handlers, resource readers and cancel callbacks still
    /// run on the server's thread, so tools need no changes; see
    /// docs/design/0015-threaded-transport.md.
    explicit Server(ServerThreading threading, QObject *parent = nullptr);
    /// @brief Closes all listeners and ends all sessions (without emitting signals).
    ~Server() override;

    // --- identity -------------------------------------------------------

    /// @brief Sets the serverInfo reported to clients (defaults to the application name/version).
    void setServerInfo(const QString &name, const QString &version);
    /// @brief The serverInfo name.
    QString serverName() const;
    /// @brief The serverInfo version.
    QString serverVersion() const;

    /// @brief Sets the instructions text returned by initialize, which tells
    ///        the model how to use this server.
    void setInstructions(const QString &instructions);
    /// @brief Appends a paragraph to the instructions unless it is already present.
    ///        Tool sets use this to describe themselves.
    void appendInstructions(const QString &paragraph);
    /// @brief The current instructions text.
    QString instructions() const;

    // --- transports -----------------------------------------------------

    /// @brief Starts (or restarts) the Streamable HTTP transport.
    ///
    /// If the server is already listening, the current listener is only
    /// replaced once the new one is up, so a failed call changes nothing.
    /// (Restarting on the same port releases it first.)
    /// @param address Address to bind; localhost by default.
    /// @param port Port to bind; 0 picks a free port (see httpPort()).
    /// @param path Endpoint path.
    /// @return Whether the server is now listening.
    bool listenHttp(const QHostAddress &address = QHostAddress::LocalHost, quint16 port = 0,
                    const QString &path = QStringLiteral("/mcp"));
    /// @brief Whether the HTTP transport is listening.
    bool isListeningHttp() const;
    /// @brief The HTTP port, or 0 if not listening.
    quint16 httpPort() const;
    /// @brief The endpoint URL clients should use, or an empty URL.
    QUrl httpUrl() const;

    /// @brief Requires "Authorization: Bearer <token>" on HTTP requests
    ///        (an empty token disables the check). May be called before or after listenHttp().
    void setHttpAuthToken(const QString &token);

    /// @brief Starts (or restarts) the HTTP listener of @p profile, whose sessions get that
    ///        profile (design 0081). There is one HTTP listener per profile; listenHttp()
    ///        without a profile is the ToolProfile::Full one. Since 1.15.
    bool listenHttp(const QHostAddress &address, quint16 port, ToolProfile profile,
                    const QString &path = QStringLiteral("/mcp"));
    /// @brief Whether @p profile's HTTP listener is open. Since 1.15.
    bool isListeningHttp(ToolProfile profile) const;
    /// @brief The port of @p profile's HTTP listener, or 0. Since 1.15.
    quint16 httpPort(ToolProfile profile) const;
    /// @brief The URL of @p profile's HTTP listener, or an empty URL. Since 1.15.
    QUrl httpUrl(ToolProfile profile) const;
    /// @brief The token of @p profile's HTTP listener. Without one of its own (an empty
    ///        @p token), it requires the ToolProfile::Full listener's, so a monitoring
    ///        client can be given a token that opens only its own listener. Since 1.15.
    void setHttpAuthToken(const QString &token, ToolProfile profile);

    /// @brief Starts (or restarts) the local socket transport.
    ///
    /// Socket access is restricted to the current user. A stale socket file
    /// left by a crashed process is replaced. As with listenHttp(), a failed
    /// call leaves the current listener running (unless it used the same name).
    /// @return False if the name is empty or already used by a live server.
    bool listenLocal(const QString &name);
    /// @brief Whether the local socket transport is listening.
    bool isListeningLocal() const;
    /// @brief The full socket path or pipe name, or an empty string.
    QString localServerName() const;
    /// @brief Starts (or restarts) the local socket listener of @p profile (design 0081).
    ///        listenLocal() without a profile is the ToolProfile::Full one. Since 1.15.
    bool listenLocal(const QString &name, ToolProfile profile);
    /// @brief Whether @p profile's local socket listener is open. Since 1.15.
    bool isListeningLocal(ToolProfile profile) const;
    /// @brief The socket path or pipe name of @p profile's local listener, or an empty
    ///        string. Since 1.15.
    QString localServerName(ToolProfile profile) const;

    /// @brief Starts the listeners configured by environment variables.
    ///
    /// - `SONDE_HTTP`: `<port>` or `<host>:<port>` (host defaults to 127.0.0.1)
    /// - `SONDE_LOCAL`: local socket name
    /// - `SONDE_TOKEN`: bearer token for HTTP
    /// - `SONDE_PROFILE`: `full` (the default), `observe` or `monitor`: the profile of
    ///   the listeners it starts (design 0081)
    ///
    /// For development setups with several checkouts, `{instance}` in
    /// `SONDE_LOCAL` is replaced by instanceKey(), e.g. `myapp-mcp-{instance}`,
    /// and in `SONDE_HTTP`, `{instance}` or `{instance:<low>-<high>}` by a port
    /// from that range (default 28600-29599) chosen by the key, or the next
    /// free one after it if that one is taken. A release build
    /// shouldn't call this function at all (see release.md).
    ///
    /// @return Whether at least one listener was started.
    bool listenFromEnvironment();

    /// @brief Stops all listeners and ends all sessions.
    void close();

    // --- tools ----------------------------------------------------------

    /// @brief Registers (or replaces) a synchronous tool.
    void addTool(const ToolDefinition &definition, ToolHandler handler);
    /// @brief Registers (or replaces) an asynchronous tool.
    void addAsyncTool(const ToolDefinition &definition, AsyncToolHandler handler);
    /// @brief Unregisters a tool. @return Whether it existed.
    bool removeTool(const QString &name);
    /// @brief Whether a tool with this name is registered.
    bool hasTool(const QString &name) const;
    /// @brief Names of all registered tools, sorted.
    QStringList toolNames() const;

    // --- resources ------------------------------------------------------

    /// @brief Registers (or replaces) a resource.
    void addResource(const ResourceDefinition &definition, ResourceReader reader);
    /// @brief Unregisters a resource. @return Whether it existed.
    bool removeResource(const QString &uri);
    /// @brief Registers (or replaces) a resource template (design 0111).
    ///
    /// A client reads `app://orders/1042` from the template `app://orders/{id}`; @p reader
    /// gets the URI and `{"id": "1042"}`. A resource added with addResource() answers its
    /// URI first; then the templates, in the order they were first added, and the first
    /// that matches answers. Adding a template with the same uriTemplate replaces it.
    ///
    /// @return false, with a warning saying why, for a template that uses more of RFC 6570
    ///         than `{name}` and `{+name}` (see ResourceTemplateDefinition); nothing is
    ///         registered then.
    bool addResourceTemplate(const ResourceTemplateDefinition &definition,
                             ResourceTemplateReader reader);
    /// @brief Unregisters a resource template. @return Whether it existed.
    bool removeResourceTemplate(const QString &uriTemplate);
    /// @brief Sends notifications/resources/updated to clients subscribed to @p uri.
    void notifyResourceUpdated(const QString &uri);

    // --- events ---------------------------------------------------------

    /// @brief Adds a source of events.
    ///
    /// The server takes ownership if the source has no parent. The
    /// event_read/event_wait tools and an `events://<name>` resource are
    /// registered for it.
    void addEventSource(EventSource *source);
    /// @brief The live event sources.
    QList<EventSource *> eventSources() const;
    /// @brief Sets how many events are kept (default 5000, minimum 1).
    void setEventBufferCapacity(int capacity);
    /// @brief How many events are kept.
    int eventBufferCapacity() const;

    /// @brief Sends a log notification to every client whose level permits
    ///        it, without recording it as an event.
    void sendLogMessage(LogLevel level, const QString &logger, const QJsonValue &data);

    // --- sessions -------------------------------------------------------

    /// @brief Number of connected sessions (initialized or not).
    int sessionCount() const;

    /// @brief Asks @p approval, on the server's thread, before each new client is let in
    ///        (design 0033).
    ///
    /// It is called when a client sends its first initialize. Until it calls
    /// SessionRequest::approve() or deny(), the client gets only ping answered; with
    /// neither within limits().approvalTimeout, the client is refused. Without an
    /// approval (the default, or an empty one), every client is let in at once. Applies
    /// to clients that start afterwards: set it before listening.
    void setSessionApproval(SessionApproval approval);

    /// @brief The connected clients that were let in, oldest first.
    QList<SessionInfo> sessions() const;
    /// @brief Ends session @p id as if its client had disconnected: its calls are
    ///        cancelled, and its connection closed. sessionEnded follows.
    /// @return Whether there was such a session.
    bool endSession(const QString &id);

    /// @brief The threads the server uses (chosen when it was created).
    ServerThreading threading() const;

    /// @brief Sets whether stall events carry samples of the blocked thread's stack
    ///        (design 0016). The default, StackSampling::DuringStalls, samples only a thread
    ///        that a StallEventSource of this server watches, only while it is blocked, and
    ///        only while the server listens. Choose StackSampling::Off if the application
    ///        can't have that: on Linux a sample is taken by a signal, which makes a blocking
    ///        call such as poll() return early with EINTR, and needs a signal the application
    ///        doesn't use (SIGURG, else SIGRTMIN + 3, or SONDE_STACK_SAMPLES_SIGNAL). The user
    ///        turns it off with SONDE_STACK_SAMPLES=off. Off also refuses app_stall_arm.
    void setStackSampling(StackSampling sampling);
    /// @brief Whether stall events carry stack samples (see setStackSampling()).
    StackSampling stackSampling() const;

    /// @brief Sets the resource limits. Applies to new connections, sessions and calls.
    void setLimits(const ServerLimits &limits);
    /// @brief The current resource limits.
    ServerLimits limits() const;

Q_SIGNALS:
    /// @brief A client completed initialize.
    void sessionStarted(const QString &sessionId, const QJsonObject &clientInfo);
    /// @brief An initialized session ended (disconnect, DELETE, expiry or close()).
    void sessionEnded(const QString &sessionId);

private:
    friend class ServerPrivate;
    PrivatePtr<ServerPrivate> d; ///< Implementation.
};

} // namespace Sonde
