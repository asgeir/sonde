#pragma once

/// @file server_p.h
/// @brief Internal declarations shared by the core implementation files.
///        Not part of the public API.

#include "eventstack_p.h"
#include "httpparser_p.h"
#include "latecalls_p.h"
#include "maincalls_p.h"
#include "stacksampler_p.h"
#include "stalleventsource_p.h"
#include "trace_p.h"
#include "uritemplate_p.h"

#include <sonde/eventsource.h>
#include <sonde/expected.h>
#include <sonde/server.h>
#include <sonde/stalleventsource.h>

#include <QtCore/QElapsedTimer>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QHash>
#include <QtCore/QMap>
#include <QtCore/QPointer>
#include <QtCore/QRegularExpression>
#include <QtCore/QSet>
#include <QtCore/QThread>
#include <QtCore/QTimer>

#include <array>
#include <atomic>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <vector>

QT_BEGIN_NAMESPACE
class QLocalServer;
class QLocalSocket;
class QTcpServer;
class QTcpSocket;
QT_END_NAMESPACE

namespace Sonde {

/// @brief @p value as compact JSON text, e.g. `"abc"`, `42` or `{"x":1}`.
inline QString jsonText(const QJsonValue &value)
{
    const QString wrapped =
            QString::fromUtf8(QJsonDocument(QJsonArray{ value }).toJson(QJsonDocument::Compact));
    return wrapped.mid(1, wrapped.size() - 2); // strip the array brackets
}

/// @brief JSON-RPC 2.0 message helpers.
namespace JsonRpc {

/// @brief Standard JSON-RPC error codes.
enum ErrorCode {
    ParseError = -32700, ///< Invalid JSON.
    InvalidRequest = -32600, ///< Not a valid request object.
    MethodNotFound = -32601, ///< Unknown method.
    InvalidParams = -32602, ///< Invalid method parameters.
    InternalError = -32603, ///< Internal error.
    /// A request before the session was admitted (LSP's "server not initialized"; MCP
    /// defines none): initialize wasn't sent, or the client waits for approval (design 0033).
    NotAdmitted = -32002,
    /// Sonde's own (design 0074): the request was cancelled, answered only where a response
    /// is required anyway (an HTTP POST holding that one request).
    Cancelled = -31004,
    /// Sonde's own, for 2026-07-28 requests (design 0073): not approved, or refused by the
    /// user. Legacy requests keep NotAdmitted.
    Refused = -31001,
    /// MCP 2026-07-28's UnsupportedProtocolVersionError, with data.supported and
    /// data.requested.
    UnsupportedProtocolVersion = -32022,
    /// MCP 2026-07-28's HeaderMismatch, over HTTP: a required header is missing, or doesn't
    /// match the body (design 0073, phase 2).
    HeaderMismatch = -32020,
    /// The Events extension's NotFound (design 0075): no such event type, with data.kind.
    NotFound = -32023,
    /// The Events extension's ResourceExhausted: data.limit names the limit, data.max it.
    ResourceExhausted = -32025,
};
/// @brief A success response.
QJsonObject result(const QJsonValue &id, const QJsonValue &result);
/// @brief An error response (a missing id becomes null).
QJsonObject error(const QJsonValue &id, int code, const QString &message,
                  const QJsonValue &data = { });
/// @brief A notification; params are omitted when empty.
QJsonObject notification(const QString &method, const QJsonObject &params);
/// @brief Whether @p message is a request (has both method and id).
bool isRequest(const QJsonObject &message);
/// @brief Whether @p message must be answered: it has an id and is not itself a response.
bool expectsResponse(const QJsonObject &message);

} // namespace JsonRpc

/// @brief Delivers the response to one request. An empty response means the request was
///        cancelled and gets no answer; the transport only counts it as done (design 0074).
using ReplyFunction = std::function<void(const QJsonObject &response)>;

/// @brief A JSON-RPC id serialized for use as a hash key.
QString requestKey(const QJsonValue &id);
/// @brief Delivers a server-to-client message on a session's stream. @return Whether it was
///        written: false while the connection is above its write mark (design 0074).
using NotifyFunction = std::function<bool(const QJsonObject &message)>;

class ToolCallPrivate;
class HomeLink;

/// @brief Shared state behind SessionRequest handles (design 0033). Answered once: by the
///        application (approve, deny), the timeout, or the client going away.
class SessionRequestPrivate
{
public:
    /// @brief What happens on an answer: run on the sessions' thread, with whether the
    ///        client is let in, the most it may do, and, if not let in, why.
    using Continuation =
            std::function<void(bool approved, ToolProfile granted, const QString &reason)>;

    QJsonObject clientInfo; ///< From initialize.
    QString transport; ///< "local" or "http".
    SessionPeer peer; ///< What the operating system says.
    ToolProfile profile = ToolProfile::Full; ///< The listener's (design 0081).

    /// @brief Answers the request, unless it already was. @p byApplication is false for
    ///        the timeout and a client that went away, which run the cancel callbacks.
    ///        @p granted is the most an approved client may do (design 0081).
    /// @return Whether this was the answer.
    bool settle(bool approved, const QString &reason, bool byApplication,
                ToolProfile granted = ToolProfile::Full);
    /// @brief Whether it was answered.
    bool isAnswered() const;
    /// @brief Adds a callback for an answer that isn't the application's.
    void onCancelled(std::function<void()> callback);
    /// @brief Sets what happens on the answer, and where cancel callbacks run.
    void arm(Continuation continuation, std::shared_ptr<HomeLink> home);
    /// @brief A handle on @p state, for the application.
    static SessionRequest handle(std::shared_ptr<SessionRequestPrivate> state)
    {
        return SessionRequest(std::move(state));
    }

private:
    mutable std::mutex m_mutex; ///< Guards everything below.
    bool m_answered = false; ///< Whether it was answered.
    Continuation m_continuation; ///< What the answer does.
    std::shared_ptr<HomeLink> m_home; ///< Where cancel callbacks run.
    QList<std::function<void()>> m_cancelHandlers; ///< Run when it ends without an answer.
};

/// @brief Which call stacks event_read gives its events (designs 0150, 0196).
enum class EventStacks {
    None, ///< None.
    Folded, ///< Each event's, with runs of Qt's and Sonde's frames folded.
    Full, ///< Each event's, every frame.
};

/// @brief Filter shared by event_read and event_wait.
struct EventFilter
{
    QStringList sources; ///< Accepted source names; empty accepts all.
    LogLevel minLevel = LogLevel::Debug; ///< Minimum severity.
    QString contains; ///< Case-insensitive substring of message or category.
    QRegularExpression regex; ///< Pattern matched against message or category.
    QString category; ///< The exact category; empty accepts all (the Events extension).
    quint64 since = 0; ///< Only events with a greater sequence number.
    EventStacks stacks = EventStacks::None; ///< Each event's call stack, if it has one.

    /// @brief Whether @p event passes the filter.
    bool matches(const Event &event) const;
    /// @brief Parses the common filter arguments of event_read/event_wait.
    /// @return The filter, or std::nullopt with @p error set.
    static std::optional<EventFilter> fromArguments(const QJsonObject &args, QString *error);
};

/// @brief State of one MCP session (one local connection, or one HTTP Mcp-Session-Id).
struct Session
{
    /// @brief How far a session is from being answered (design 0033).
    enum class Admission {
        New, ///< initialize not sent yet: only initialize and ping are answered.
        Waiting, ///< initialize sent; the application hasn't approved the client yet.
        Admitted, ///< initialize answered: every request is.
    };

    QString id; ///< Session id (a UUID).
    Admission admission = Admission::New; ///< Whether its requests are answered.
    QString transport; ///< "http" or "local".
    /// @brief The listener (an HttpTransport or LocalTransport) that created it: another
    ///        listener, which may have another profile, doesn't answer for it (design 0081).
    const QObject *listener = nullptr;
    /// @brief What it may do: its listener's profile, lowered by the approval (design 0081).
    ToolProfile profile = ToolProfile::Full;
    /// @brief A 2026-07-28 HTTP request's own, for as long as it is answered: no session to
    ///        the application, which doesn't see it in sessions() or the session signals
    ///        (design 0073, decision 3).
    bool sessionless = false;
    QString protocolVersion; ///< Negotiated version; empty until initialize.
    QJsonObject clientInfo; ///< clientInfo from initialize.
    QJsonObject clientCapabilities; ///< capabilities from initialize.
    bool initialized = false; ///< Whether notifications/initialized arrived.
    LogLevel logLevel = LogLevel::Info; ///< Minimum level for log notifications.
    QSet<QString> subscriptions; ///< Subscribed resource URIs.
    NotifyFunction notify; ///< Stream to the client; empty if none is open.
    /// @brief A call's progress goes only on the answer to its own request: set for a
    ///        session over HTTP, whose notify is its GET stream (design 0118).
    bool progressOnRequest = false;
    /// @brief The answers to this session's requests being answered over HTTP, by request
    ///        key: where each call's progress goes (design 0118).
    QHash<QString, NotifyFunction> requestStreams;
    QHash<QString, std::weak_ptr<ToolCallPrivate>>
            activeCalls; ///< In-flight tool calls by request key.
    /// @brief Resource reads and Sonde's own methods in flight, which count with the tool
    ///        calls against ServerLimits::maxConcurrentToolCalls (design 0074).
    int otherRequestsInFlight = 0;
    QElapsedTimer lastActivity; ///< Time since the last message (for expiry).
    SessionPeer peer; ///< What the operating system says about the client.
    QDateTime started; ///< When it was admitted.
    /// @brief ServerPrivate::listChanges when it was admitted: it is told only of later ones.
    quint64 listChangesSeen = 0;
    /// @brief The application's decision while admission is Waiting (design 0033).
    std::shared_ptr<SessionRequestPrivate> pendingApproval;

    /// @brief A 2026-07-28 request that arrived while the application was asked about the
    ///        client: answered once it decides (design 0073, decision 2).
    struct WaitingRequest
    {
        QString method; ///< The request's method.
        QJsonValue id; ///< Its id.
        QJsonObject params; ///< Its parameters.
        ReplyFunction reply; ///< Where its answer goes (2026-07-28 shape already).
    };
    QList<WaitingRequest> waiting; ///< Waiting for the application's decision, in order.

    /// @brief An open subscriptions/listen request (design 0073, decision 5).
    struct Listen
    {
        QJsonValue id; ///< The request's id, which is the subscription id.
        bool toolsListChanged = false; ///< Sends notifications/tools/list_changed.
        bool resourcesListChanged = false; ///< Sends notifications/resources/list_changed.
        QSet<QString> resourceSubscriptions; ///< Sends notifications/resources/updated for these.
        bool eventsListChanged = false; ///< Sends notifications/events/list_changed (0075).
        ReplyFunction reply; ///< Ends it, with a completion result.
        /// @brief ServerPrivate::listChanges when it began: it is told only of later ones.
        quint64 listChangesSeen = 0;
    };
    QHash<QString, Listen> listens; ///< Open subscriptions/listen requests, by request key.

    /// @brief An open events/stream request (design 0075).
    struct EventStream
    {
        QJsonValue id; ///< The request's id, which is the subscription id.
        QString name; ///< The event type, which is the source's name.
        EventFilter filter; ///< Its arguments; `since` unused.
        quint64 cursor = 0; ///< The newest event looked at for it.
        int heartbeatMs = 0; ///< The granted heartbeat interval.
        std::shared_ptr<QTimer> heartbeat; ///< Fires when it has been quiet that long.
        bool gap = false; ///< Events were skipped above the write mark (design 0074).
        ReplyFunction reply; ///< Ends it, with a completion result.
    };
    QHash<QString, EventStream> streams; ///< Open events/stream requests, by request key.

    /// @brief Whether this session speaks 2026-07-28: its first request was a modern one
    ///        rather than initialize. It gets no log notifications, and hears of changes
    ///        only through subscriptions/listen.
    bool isModern() const;
};
/// @brief Sessions are shared between the registry and in-flight calls.
using SessionPtr = std::shared_ptr<Session>;

/// @brief Shared state behind ToolCall handles.
/// @brief A thread-safe way to run code on the server's thread, which stays safe
///        while the server is being destroyed.
///
/// Shared by the server and its tool calls. Another thread finishing a call
/// posts the reply through run(); the server clears target before it is
/// destroyed, under the same mutex, so nothing is ever posted to a dead
/// object (QMetaObject::invokeMethod() on an object being destroyed in another
/// thread is a race).
class HomeLink
{
public:
    /// @brief Links to @p target, which lives on @p thread (by default its current thread).
    explicit HomeLink(QObject *target, QThread *thread = nullptr)
        : m_thread(thread ? thread : target->thread()), m_target(target)
    {
    }

    /// @brief Runs @p fn on the link's thread: right away if called there, queued otherwise.
    ///
    /// Code for the link's own thread always runs inline, even after clear():
    /// that thread is the one tearing the server down, so nothing goes away
    /// underneath it, and ~Server needs it to run the cancel callbacks of the
    /// calls it ends. Posts from other threads are dropped once cleared.
    void run(std::function<void()> fn)
    {
        if (QThread::currentThread() == m_thread) {
            fn();
            return;
        }
        post(std::move(fn));
    }

    /// @brief Queues @p fn to the link's thread, even when called there, so it runs
    ///        from the event loop and never inside the caller. Dropped once cleared.
    void post(std::function<void()> fn)
    {
        const std::scoped_lock lock(m_mutex);
        if (!m_target)
            return;
        // Posting is quick, and the lock keeps the server alive until it is done.
        // The hand-over mutex is taken around posting and again, once, before
        // the posted function touches anything it captured. That costs nothing
        // measurable, and makes the hand-over visible to ThreadSanitizer, which
        // can't see the locking inside Qt's event queue unless Qt itself was
        // built with it.
        const std::scoped_lock handOver(handOverMutex());
        QMetaObject::invokeMethod(
                m_target,
                [fn = std::move(fn)] {
                    {
                        const std::scoped_lock waitForSender(handOverMutex());
                    }
                    fn();
                },
                Qt::QueuedConnection);
    }

    /// @brief Orders posted functions after their posting, for ThreadSanitizer (see run()).
    static std::mutex &handOverMutex()
    {
        static std::mutex m;
        return m;
    }

    /// @brief Called by the server when it starts being destroyed: from now on,
    ///        posts from other threads are dropped.
    void clear()
    {
        const std::scoped_lock lock(m_mutex);
        m_target = nullptr;
    }

    /// @brief The thread the link runs code on.
    QThread *thread() const { return m_thread; }

private:
    QThread *m_thread; ///< Where run() runs code (fixed at construction).
    std::mutex m_mutex; ///< Guards m_target.
    QObject *m_target = nullptr; ///< Receives posts; nullptr once cleared.
};

/// @brief The shared state of one tool call.
///
/// Thread safety: a handler may finish the call, report progress and register
/// cancel handlers from any thread. The fields set when the call is created
/// (server, session, ids, arguments, ...) never change. finished, cancelled,
/// reply, context and cancelHandlers are guarded by mutex. Replies,
/// progress notifications and the bookkeeping in the session always happen
/// on the server's thread, through link.
class ToolCallPrivate
{
public:
    /// @brief Answers with an error if no handler finished the call (or, once the
    ///        application has quit, with quitResult()).
    ~ToolCallPrivate();

    /// @brief The answer to a call the application quit during: not an error, since the
    ///        call may have quit it (Ctrl+Q, a Quit button).
    static ToolResult quitResult(const QString &toolName);

    /// @brief Sends the result (unless cancelled) and releases the call's resources.
    void finish(const ToolResult &result);
    /// @brief Finishes the call with @p result only if its handler hasn't started,
    ///        in one step with the check. @return Whether it did.
    bool expire(const ToolResult &result);
    /// @brief Marks the call cancelled, runs cancel handlers, and finishes it silently.
    void cancel();
    /// @brief Answers a started call that hasn't finished with @p result, and runs its
    ///        cancel handlers, while its handler may still be running (design 0058). A
    ///        later finish() goes to lateLog instead of the client.
    /// @return Whether it answered.
    bool answerEarly(const ToolResult &result);

private:
    /// @brief finish() and expire(): finishes unless finished already (or, with
    ///        @p onlyIfNotStarted, unless started). @return Whether it finished.
    bool complete(const ToolResult &result, bool onlyIfNotStarted);

public:
    QPointer<Server> server; ///< Owning server (may be gone; dereference on link's thread only).
    std::shared_ptr<HomeLink> link; ///< To the sessions' thread: replies, progress, bookkeeping.
    std::shared_ptr<HomeLink>
            guiLink; ///< To the server's thread: the handler and cancel callbacks.
    std::weak_ptr<Session> session; ///< Calling session (may be gone).
    QString sessionId; ///< Id of the calling session.
    ToolProfile profile = ToolProfile::Full; ///< The calling session's (design 0081).
    QString toolName; ///< Called tool.
    QJsonObject arguments; ///< Call arguments.
    QJsonValue requestId; ///< JSON-RPC request id.
    QString requestKey; ///< requestId serialized, for lookups.
    QJsonValue progressToken; ///< _meta.progressToken, if any.
    QJsonObject meta; ///< The request's _meta (design 0071 reads "sonde/structured" there).
    std::mutex mutex; ///< Guards the fields below (the atomics are written under it too).
    ReplyFunction reply; ///< Delivers the response (call it on the server's thread).
    std::atomic<bool> finished = false; ///< Whether the call was answered or cancelled.
    std::atomic<bool> cancelled = false; ///< Whether the call was cancelled.
    std::atomic<bool> started = false; ///< Whether its handler started (set under mutex).
    qint64 postedAtMs = 0; ///< When it was posted to the server's thread (ServerPrivate::nowMs()).
    bool namesAsked = false; ///< Other threads' new objects were asked their names (0119).
    std::atomic<qint64> startedAtMs = 0; ///< When its handler started (ServerPrivate::nowMs()).
    /// @brief Whether its handler function has returned; it may finish the call later.
    std::atomic<bool> handlerReturned = false;
    bool answeredEarly = false; ///< Whether answerEarly() answered it (under mutex).
    qint64 answeredAtMs = 0; ///< When answerEarly() answered it (under mutex).
    /// @brief Where a finish after answerEarly() is noted, for the stalls event.
    std::shared_ptr<Detail::LateCallLog> lateLog;
    /// @brief Set once the application leaves its main event loop: a call dropped after
    ///        that is answered with "the application quit", not an internal error.
    std::shared_ptr<const std::atomic<bool>> quitting;
    QObject *context = nullptr; ///< Lifetime object for handlers; see ToolCall::context().
    QList<std::function<void()>> cancelHandlers; ///< Callbacks registered with onCancelled().
    QStringList matchNotes; ///< Notes on specs that matched several objects (design 0037).
};

/// @brief The event buffer and the event_wait waiters. Thread-safe.
///
/// Events are recorded on the thread that emits them, so they reach the buffer,
/// and the events_* tools that read it on the worker, even while the server's
/// thread is blocked (design 0015, phase 5). record() may run deep inside
/// arbitrary code, a message handler say, so it only does bookkeeping under its
/// mutex. What touches sessions, the log notifications and the answers to
/// matched waiters, is queued as pending work, and a flush that drains it is
/// posted (never run inline) to the sessions' thread.
class EventBuffer
{
public:
    /// @brief A pending event_wait call.
    struct Waiter
    {
        EventFilter filter; ///< What to wait for.
        ToolCall call; ///< The call to answer.
        int limit = 50; ///< Maximum events to return.
    };
    /// @brief A waiter that matched, with the events to answer it with.
    struct Match
    {
        ToolCall call; ///< The call to answer.
        QList<Event> events; ///< The matching events, oldest first.
    };
    /// @brief Work for the sessions' thread, taken by takePending().
    struct Pending
    {
        QList<Event> events; ///< Events to send as log notifications, in order.
        QList<Match> matches; ///< Waiters to answer.
    };

    /// @brief Buffers @p incoming with the next sequence number, matches waiters,
    ///        and posts the flush if none is pending. Safe from any thread.
    void record(const Event &incoming);
    /// @brief What scan() found.
    struct Scan
    {
        QList<Event> events; ///< The matching events, oldest first.
        quint64 cursor = 0; ///< The newest event looked at, matched or not.
        bool hasMore = false; ///< More matching events follow the limit.
        bool lost = false; ///< Events after the filter's `since` left the buffer unread.
        bool aged = false; ///< Matching events older than `notBefore` were skipped.
    };
    /// @brief Up to @p limit events after @p filter's `since` that match it, for the Events
    ///        extension (design 0075). A `since` later than the newest event is taken as
    ///        the newest. Matching events older than @p notBefore (if valid) are skipped.
    Scan scan(const EventFilter &filter, int limit, const QDateTime &notBefore) const;
    /// @brief Matching events (see ServerPrivate::queryEvents()).
    SONDE_CORE_EXPORT QList<Event> query(const EventFilter &filter, int limit, bool newest) const;
    /// @brief The matching events after @p waiter's filter, or, if there are none,
    ///        registers the waiter, in one step, so no event is missed in between.
    QList<Event> queryOrWait(const std::shared_ptr<Waiter> &waiter);
    /// @brief Removes @p waiter. @return Whether it was still waiting: only the
    ///        one who removes it (a match, the timeout, a cancel) may answer it.
    bool removeWaiter(const std::shared_ptr<Waiter> &waiter);
    /// @brief Takes the pending work, and allows the next flush to be posted.
    Pending takePending();
    /// @brief Where and what the flush is: @p link is the sessions' thread (nullptr: none).
    void setFlush(std::shared_ptr<HomeLink> link, std::function<void()> flush);

    /// @brief Sequence number of the newest event so far (0 if none).
    SONDE_CORE_EXPORT quint64 lastSequence() const;
    /// @brief Sequence number of the oldest buffered event (0 if none).
    quint64 firstSequence() const;
    /// @brief Maximum buffered events.
    int capacity() const;
    /// @brief Sets the capacity (at least 1), dropping the oldest events if needed.
    void setCapacity(int capacity);

private:
    /// @brief query() without the lock.
    QList<Event> queryLocked(const EventFilter &filter, int limit, bool newest) const;
    /// @brief Drops the oldest events beyond the capacity (lock held).
    void trimLocked();

    mutable std::mutex m_mutex; ///< Guards everything below.
    std::deque<Event> m_events; ///< Ring buffer, oldest first.
    /// @brief The stack of each of m_events, or null (design 0150).
    std::deque<std::shared_ptr<const Detail::EventCallStack>> m_stacks;
    int m_capacity = 5000; ///< Maximum buffered events.
    quint64 m_nextSequence = 1; ///< Sequence number of the next event.
    quint64 m_dropped = 0; ///< Events evicted from the buffer.
    QList<std::shared_ptr<Waiter>> m_waiters; ///< Pending event_wait calls.
    Pending m_pending; ///< Not yet flushed.
    bool m_flushPosted = false; ///< Whether a flush is on its way.
    std::shared_ptr<HomeLink> m_flushLink; ///< Where the flush is posted.
    std::function<void()> m_flush; ///< The flush.
};

class HttpTransport;
class LocalTransport;

/// @brief Index of @p profile in the per-profile arrays (design 0081).
constexpr std::size_t profileSlot(ToolProfile profile)
{
    return static_cast<std::size_t>(profile);
}
/// @brief Every profile, lowest first.
constexpr std::array<ToolProfile, 3> kAllProfiles{ ToolProfile::Monitor, ToolProfile::Observe,
                                                   ToolProfile::Full };

/// @brief What dispatch needs to know about the registries, as an immutable snapshot.
///
/// The registries (tools, resources, instructions, server info) belong to the
/// server's thread. Dispatch reads this snapshot instead, so that it never
/// needs that thread: today they are the same thread, but with a worker thread
/// for the transports (docs/design/0015-threaded-transport.md) dispatch must keep
/// answering tools/list or initialize while the server's thread is busy.
/// ServerPrivate::publishCatalog() builds a new one after every change.
struct Catalog
{
    QString name; ///< serverInfo name.
    QString version; ///< serverInfo version.
    /// @brief The instructions for each profile, indexed by ToolProfile (design 0081).
    std::array<QString, 3> instructions;
    /// @brief The tools/list entries each profile lists, indexed by ToolProfile.
    std::array<QJsonArray, 3> toolsList;
    QHash<QString, ToolDefinition> tools; ///< Definitions by name, for argument validation.
    QHash<QString, ToolProfile> toolProfiles; ///< The lowest profile that lists each tool.
    /// @brief Handlers of the tools that run on the sessions' thread (see ServerPrivate::addThreadSafeTool()).
    QHash<QString, AsyncToolHandler> threadSafeHandlers;
    QJsonArray resourcesList; ///< resources/list entries, by URI.
    QJsonArray resourceTemplatesList; ///< resources/templates/list entries (design 0111).
    /// @brief The resources read on the sessions' thread (see ServerPrivate::addThreadSafeResource()).
    QHash<QString, std::pair<ResourceDefinition, ResourceReader>> threadSafeResources;
    /// @brief The names of Sonde's own JSON-RPC methods (see ServerPrivate::addMethod()).
    QSet<QString> methods;
    QJsonArray eventsList; ///< events/list entries, one per event source (design 0075).
    QSet<QString> eventTypes; ///< Their names.
};

/// @brief Implementation of Server: registries, sessions, dispatch and events.
class ServerPrivate
{
public:
    /// @brief Sets defaults from the application and wires the coalescing timers.
    explicit ServerPrivate(Server *server);
    /// @brief Destroys the implementation.
    ~ServerPrivate();

    /// @brief The implementation of @p server (for internal code such as the fuzzers).
    static ServerPrivate *get(Server *server) { return server->d.get(); }
    /// @brief The private part of @p server.
    static const ServerPrivate *get(const Server *server) { return server->d.get(); }
    /// @brief The shared state of @p call, or null for an invalid handle.
    static const ToolCallPrivate *state(const ToolCall &call) { return call.d.get(); }

    Server *q; ///< Public object.
    std::shared_ptr<HomeLink> homeLink; ///< To the server's thread; cleared in ~Server.

    // --- threads (docs/design/0015-threaded-transport.md)
    ServerThreading threading = ServerThreading::ServerThread; ///< Chosen by the constructor.
    std::unique_ptr<QThread> ioThread; ///< The worker, in WorkerThread mode once started.
    QObject *ioContext = nullptr; ///< Lives on the worker: the target of ioLink, parent of timers.
    /// @brief To the thread that owns the transports and sessions: the worker in
    ///        WorkerThread mode, otherwise the same as homeLink.
    std::shared_ptr<HomeLink> ioLink;
    std::atomic<int> sessionCounter = 0; ///< sessions.size(), readable from any thread.

    /// @brief Starts the worker thread if the mode asks for one and it isn't running yet.
    void ensureIoThread();
    /// @brief Runs @p fn on the sessions' thread and waits for it (inline if already
    ///        there). Only the server's thread may wait for the worker, never the reverse.
    void runOnIo(const std::function<void()> &fn) const;
    /// @brief The object timers for the sessions' thread are parented to.
    QObject *ioObject() const { return ioContext ? ioContext : q; }
    /// @brief Stops the worker, after the transports and sessions on it are gone.
    void stopIoThread();
    /// @brief Closes the server and stops its worker while the application is still whole:
    ///        for a server that is a child of the QCoreApplication, whose destructor runs
    ///        after the application stops delivering events, so the worker would never run
    ///        what close() posts to it. Called from a post routine (see ensureIoThread()).
    void closeBeforeTheApplicationGoes();

    // --- responsiveness (design 0015, phase 4)
    /// @brief Milliseconds on a monotonic clock, comparable between threads.
    SONDE_CORE_EXPORT static qint64 nowMs(); // Gui's model_read sets lastGuiTickMs too
    mutable std::atomic<qint64> lastGuiTickMs =
            0; ///< When the heartbeat last ran on the server's thread.
    /// @brief How long the server's thread hasn't run its heartbeat (0 in ServerThread mode,
    ///        where anyone asking is on that thread). Safe from any thread.
    qint64 guiUnresponsiveMs() const;
    /// @brief The error for something the server's thread didn't start in time.
    QString notRespondingMessage(const QString &what) const;
    /// @brief The answer to a call or read over ServerLimits::maxConcurrentToolCalls.
    QString tooManyInFlight() const;
    /// @brief In WorkerThread mode, finishes @p call with notRespondingMessage() if its
    ///        handler hasn't started within limits.guiResponseTimeout.
    void armStartTimeout(const std::shared_ptr<ToolCallPrivate> &call) const;
    /// @brief Asks the roots providers' new objects of other threads their names, and, if any
    ///        is coming, calls @p then once they are in or after a limit (design 0119): half
    ///        of what is left of limits.guiResponseTimeout for a call posted at
    ///        @p postedAtMs (nowMs()), so that the wait can't make it time out.
    ///        @return false, without calling @p then, if there is nothing to wait for.
    bool waitForNames(qint64 postedAtMs, std::function<void()> then) const;

    // --- a call that blocks the main thread (design 0058)
    /// @brief A resource read the server's thread has started (sessions' thread).
    struct ReadInFlight
    {
        /// @brief 0 waiting, 1 reading, 2 timed out before it started, 3 answered early,
        ///        4 answered by the reader. Exactly one of them answers.
        std::shared_ptr<std::atomic<int>> state;
        QString uri; ///< What it reads.
        QJsonValue id; ///< The request's id.
        ReplyFunction reply; ///< Answers the request (sessions' thread).
        /// @brief When the reader started, and when Sonde answered it early (nowMs()).
        struct Times
        {
            std::atomic<qint64> startedAtMs = 0; ///< Set by the reader.
            std::atomic<qint64> answeredAtMs = 0; ///< Set by the early answer.
        };
        std::shared_ptr<Times> times; ///< Shared with the reader.
    };
    QList<ReadInFlight> readsInFlight; ///< Started reads not yet answered (sessions' thread).
    /// @brief Calls answered early that finished later, for the stalls event.
    std::shared_ptr<Detail::LateCallLog> lateCalls = std::make_shared<Detail::LateCallLog>();
    /// @brief The calls whose handlers run on this thread, for the stalls event (design 0116).
    std::shared_ptr<Detail::MainThreadCalls> mainCalls =
            std::make_shared<Detail::MainThreadCalls>();
    /// @brief Set on QCoreApplication::aboutToQuit; each call holds it (see ToolCallPrivate).
    std::shared_ptr<std::atomic<bool>> quitting = std::make_shared<std::atomic<bool>>(false);
    /// @brief On the worker: runs answerBlockedCalls() every kBlockedCheckMs, for as long
    ///        as the worker runs.
    void scheduleBlockedCheck();
    /// @brief On the worker: answers the calls and reads the server's thread has been
    ///        blocked in for limits.blockedCallTimeout, and forgets the reads that ended.
    void answerBlockedCalls();
    /// @brief The early answer's message and fields, for @p what (a tool's name in
    ///        backticks, or "reading URI"), started @p startedMsAgo ago; @p inside says
    ///        whether the thread is blocked inside its handler.
    std::pair<QString, QJsonObject> blockedCallAnswer(const QString &what, qint64 startedMsAgo,
                                                      bool inside) const;
    /// @brief Registers a tool whose handler runs on the sessions' thread, so it answers
    ///        while the server's thread is blocked. It must not touch GUI objects.
    void addThreadSafeTool(const ToolDefinition &definition, AsyncToolHandler handler);
    /// @brief Registers a resource whose reader runs on the sessions' thread, like
    ///        addThreadSafeTool(). It must not touch GUI objects.
    void addThreadSafeResource(const ResourceDefinition &definition, ResourceReader reader);
    /// @brief A JSON-RPC method of Sonde's own, outside MCP and the tool list (design
    ///        0035: `sonde/recordStart` and `sonde/recordStop`, which only `sonde` calls).
    ///        It runs on the server's thread with the request's params, and returns the
    ///        result, or an error message.
    using MethodHandler = std::function<Expected<QJsonObject>(const QJsonObject &params)>;
    /// @brief Registers @p handler as method @p methodName. Call on the server's thread.
    SONDE_CORE_EXPORT void addMethod(const QString &methodName, MethodHandler handler);
    /// @brief Routes a request of an admitted session by method, in either era: tools/call,
    ///        resources/read, Sonde's own methods, and those answered at once.
    void route(const SessionPtr &session, const QString &method, const QJsonValue &id,
               const QJsonObject &params, const ReplyFunction &reply);
    /// @brief Starts a resource read or one of Sonde's own methods, counted with the
    ///        session's tool calls against ServerLimits::maxConcurrentToolCalls (design 0074).
    void startCounted(const SessionPtr &session, const QString &method, const QJsonValue &id,
                      const QJsonObject &params, const ReplyFunction &reply);
    /// @brief Answers a request for method @p method with its handler, on the server's thread.
    void startMethod(const QString &method, const QJsonValue &id, const QJsonObject &params,
                     const ReplyFunction &reply);
    /// @brief The app_status result. Call on the sessions' thread.
    ToolResult appStatus() const;
    /// @brief Server::httpUrl(@p profile), on the sessions' thread.
    QUrl httpUrlOnIo(ToolProfile profile = ToolProfile::Full) const;
    /// @brief Whether any listener is open. Call on the server's thread.
    bool isListening() const;
    QString name; ///< serverInfo name.
    QString version; ///< serverInfo version.

    /// @brief A paragraph of the instructions, and the profiles whose sessions get it
    ///        (design 0081): those from @c lowest to @c highest.
    struct Paragraph
    {
        QString text; ///< The paragraph.
        ToolProfile lowest = ToolProfile::Monitor; ///< The lowest profile that gets it.
        ToolProfile highest = ToolProfile::Full; ///< The highest.
    };
    QList<Paragraph> paragraphs; ///< The instructions, in order.
    /// @brief Adds @p text for the profiles from @p lowest to @p highest, unless the same
    ///        paragraph is there for them already. Sonde's tool sets use it to say only
    ///        what a profile's tools can do; Server::appendInstructions() is for every
    ///        profile.
    SONDE_CORE_EXPORT void appendInstructions(const QString &text, ToolProfile lowest,
                                              ToolProfile highest = ToolProfile::Full);
    /// @brief The instructions a session of @p profile gets.
    QString instructionsFor(ToolProfile profile) const;

    /// @brief Adds app_info's fields that need more than Qt Core, such as the screens and
    ///        focus, to @p info; set by Sonde::Gui (design 0156). Called on the server's
    ///        thread.
    std::function<void(QJsonObject &info)> moreAppInfo;
    /// @brief Registers app_info, unless @p server has it: installStateTools() does, and so
    ///        does Sonde::Gui's installWindowTools(), which registered it before design 0156.
    SONDE_CORE_EXPORT static void installAppInfo(Server &server);
    /// @brief Sets @p result's "instructions" to those of @p profile, or removes it if
    ///        there are none.
    void putInstructions(QJsonObject &result, ToolProfile profile) const;
    /// @brief The lowest profile that lists a tool defined as @p definition (design 0081).
    static ToolProfile profileOf(const ToolDefinition &definition);
    /// @brief Why a session of @p profile can't call @p tool, which it doesn't list.
    static QString notInProfile(const QString &tool, ToolProfile profile);

    /// @brief A registered tool.
    struct ToolEntry
    {
        ToolDefinition definition; ///< Advertised definition.
        AsyncToolHandler handler; ///< Handler (synchronous tools are wrapped).
        bool threadSafe = false; ///< Runs on the sessions' thread (internal; design 0015).
        quint64 added = 0; ///< When it was first added: an application's tools are listed so.
    };
    /// @brief A registered resource.
    struct ResourceEntry
    {
        ResourceDefinition definition; ///< Advertised definition.
        ResourceReader reader; ///< Produces the contents.
        bool threadSafe = false; ///< Read on the sessions' thread (internal; design 0015).
    };
    QMap<QString, ToolEntry> tools; ///< Tools by name.
    quint64 toolsAdded = 0; ///< Tools added so far, for ToolEntry::added.
    /// @brief Adds or replaces the tool @p entry; a replaced tool keeps its place in the list.
    void insertTool(ToolEntry entry);
    QMap<QString, ResourceEntry> resources; ///< Resources by URI.
    /// @brief A registered resource template (design 0111).
    struct ResourceTemplateEntry
    {
        ResourceTemplateDefinition definition; ///< Advertised definition.
        ResourceTemplateReader reader; ///< Produces the contents.
        Detail::UriTemplate pattern; ///< Matches a URI and takes its values.
    };
    /// @brief Resource templates, in the order they were first added: the first that
    ///        matches a URI answers it (design 0111, D3).
    std::vector<ResourceTemplateEntry> resourceTemplates;
    QHash<QString, MethodHandler> ownMethods; ///< Sonde's own methods by name (see addMethod()).

    QHash<QString, SessionPtr> sessions; ///< Live sessions by id.
    ServerLimits limits; ///< Resource limits.

    /// @brief Builds a new Catalog from the registries and makes it the current one.
    ///        Call (on the server's thread) after every change to them.
    void publishCatalog();
    /// @brief The current Catalog. Safe from any thread.
    std::shared_ptr<const Catalog> currentCatalog() const;
    mutable std::mutex catalogMutex; ///< Guards catalog.
    std::shared_ptr<const Catalog> catalog; ///< The current snapshot (replaced, never changed).
    /// @brief The HTTP listener of each profile, if any, indexed by ToolProfile (design 0081).
    std::array<std::unique_ptr<HttpTransport>, 3> http;
    /// @brief The bearer token of each profile's HTTP listener; empty for the full one's.
    std::array<QString, 3> httpTokens;
    /// @brief The token @p profile's HTTP listener requires: its own, else the full one's.
    QString httpTokenFor(ToolProfile profile) const;
    /// @brief The local socket listener of each profile, if any, indexed by ToolProfile.
    std::array<std::unique_ptr<LocalTransport>, 3> local;

    // --- sessions & dispatch

    /// @brief Creates and registers a session for @p transport, made by @p listener, whose
    ///        profile it gets.
    /// @return The session, or nullptr if limits.maxSessions has been reached.
    SessionPtr createSession(const QString &transport, const QObject *listener,
                             ToolProfile profile);
    /// @brief Creates and registers the session of one 2026-07-28 HTTP request, already
    ///        admitted: not counted against limits.maxSessions, and never shown to the
    ///        application (design 0073, decision 3).
    SessionPtr createSessionless(const QString &transport, const QObject *listener,
                                 ToolProfile profile);
    /// @brief The tool calls, resource reads and Sonde's own methods in flight that count
    ///        against limits.maxConcurrentToolCalls with @p session's: its own, or those of
    ///        every sessionless session together (design 0073, decision 3).
    qsizetype requestsInFlight(const Session &session) const;
    /// @brief The open events/stream requests that count with @p session's, in the same way.
    qsizetype eventStreamsOpen(const Session &session) const;
    /// @brief The open subscriptions/listen requests that count with @p session's, in the
    ///        same way.
    qsizetype listensOpen(const Session &session) const;
    /// @brief The number of sessions the application sees (not the sessionless ones).
    int visibleSessionCount() const;
    /// @brief Ends a session: cancels its calls, closes its stream, emits sessionEnded.
    void endSession(const QString &id);
    /// @brief Once the application has quit: answers every session's open calls with
    ///        ToolCallPrivate::quitResult(), before the transports close.
    void answerOpenCallsOnQuit();
    /// @brief endSession(), and closes its connection: for a session the server ends
    ///        (Server::endSession(), a refused client), not one whose client went.
    void closeSession(const QString &id);
    /// @brief Answers initialize, after asking the application's approval first if it
    ///        set one and this is the session's first (design 0033). Sessions' thread.
    void handleInitializeRequest(const SessionPtr &session, const QJsonValue &id,
                                 const QJsonObject &params, const ReplyFunction &reply);
    /// @brief Lets @p session in: its requests are answered from now on, and
    ///        sessionStarted is emitted. Sessions' thread.
    void admit(Session &session) const;
    /// @brief Asks the application whether to let @p session in, and calls @p answered with
    ///        its decision on the sessions' thread, unless the session has gone meanwhile.
    ///        Sets the session Waiting. Sessions' thread.
    void askApproval(
            const SessionPtr &session,
            std::function<void(const SessionPtr &, bool approved, const QString &reason)> answered);

    // --- MCP 2026-07-28 (modern.cpp, design 0073)

    /// @brief Whether @p method with @p params is a 2026-07-28 request: server/discover, or
    ///        any request but initialize whose _meta names a protocol version.
    static bool isModernRequest(const QString &method, const QJsonObject &params);
    /// @brief The one 2026-07-28 version Sonde speaks.
    static const QString &modernProtocolVersion();
    /// @brief The error for a 2026-07-28 request whose _meta is wrong (missing version or
    ///        capabilities, unsupported version), or an empty object if it is fine.
    static QJsonObject modernMetaError(const QJsonValue &id, const QJsonObject &params);
    /// @brief Answers a 2026-07-28 request: checks its _meta, answers server/discover at
    ///        once, and the rest once the client is approved, in the 2026-07-28 shape.
    void handleModernRequest(const SessionPtr &session, const QString &method, const QJsonValue &id,
                             const QJsonObject &params, const ReplyFunction &reply);
    /// @brief Answers an approved 2026-07-28 request whose reply already has its shape.
    void routeModern(const SessionPtr &session, const QString &method, const QJsonValue &id,
                     const QJsonObject &params, const ReplyFunction &reply);
    /// @brief The result of server/discover (without the fields every result gets).
    QJsonObject discoverResult(const Session &session) const;
    /// @brief Opens a subscriptions/listen stream: acknowledges what it agrees to.
    void handleListen(const SessionPtr &session, const QJsonValue &id, const QJsonObject &params,
                      const ReplyFunction &reply);
    /// @brief Ends @p session's subscriptions/listen streams: a completion result and
    ///        notifications/cancelled for each, as the server ends them.
    void endListens(Session &session);
    /// @brief Sends @p method (a list_changed) to legacy sessions, and on the listen streams
    ///        of modern ones that asked for it, if they began before change number @p change.
    void notifyListChanged(const QString &method, quint64 change);

    // --- the Events extension (design 0075), in eventsextension.cpp
    /// @brief The extension's events/list, events/poll and events/stream; false for any
    ///        other method.
    bool handleEventsRequest(const SessionPtr &session, const QString &method, const QJsonValue &id,
                             const QJsonObject &params, const ReplyFunction &reply);
    /// @brief The events/list result.
    QJsonObject eventsListResult() const;
    /// @brief @p source as an events/list entry.
    static QJsonObject eventTypeJson(const EventSource &source);
    /// @brief The events/poll answer.
    QJsonObject eventsPoll(const QJsonValue &id, const QJsonObject &params) const;
    /// @brief Opens an events/stream: `active`, then the buffered events from its cursor.
    void openEventStream(const SessionPtr &session, const QJsonValue &id, const QJsonObject &params,
                         const ReplyFunction &reply);
    /// @brief Sends each open stream the events recorded since its cursor.
    void deliverEventStreams();
    /// @brief Sends the stream @p key of @p session the events recorded since its cursor.
    ///        Writing may end the session (a failed write closes a local socket at once), so
    ///        it looks the stream up again after each message.
    void deliverEventStream(const SessionPtr &session, const QString &key);
    /// @brief Sends @p params as @p method on @p stream, tagged with its id, and restarts its
    ///        heartbeat. @return Whether it was written.
    bool notifyStream(Session &session, const Session::EventStream &stream, const QString &method,
                      QJsonObject params);
    /// @brief After a connection above its write mark drained: each of its streams that
    ///        skipped events says so with `active` and `truncated`, and carries on.
    void resumeEventStreams(const QString &sessionId);
    /// @brief Ends @p session's streams as the server closes: a completion result and
    ///        notifications/cancelled for each.
    void endEventStreams(Session &session);
    /// @brief Ends the streams whose event type has gone, with `terminated`.
    void terminateGoneEventStreams();
    /// @brief The event sources changed: the list changed, and streams of a gone type end.
    void eventTypesChanged();
    /// @brief This server's part of every cursor and event id: random, so a cursor from
    ///        an earlier run of the application is told apart (design 0075, decision 2).
    QString eventsInstance;

    /// @brief Answers each request waiting for approval on @p session with @p refusal, or
    ///        handles them all if @p refusal is empty.
    void settleWaiting(const SessionPtr &session, const QString &refusal);

    SessionApproval approval; ///< Asked before a client is let in (server's thread).
    std::atomic<bool> hasApproval{ false }; ///< Whether approval is set (any thread).
    /// @brief Dispatches one JSON-RPC message.
    /// @param session The sending session.
    /// @param message The message.
    /// @param reply Receives the response; required exactly when JsonRpc::expectsResponse().
    void handleMessage(const SessionPtr &session, const QJsonObject &message,
                       const ReplyFunction &reply);
    /// @brief Sends a notification on a session's stream (dropped if it has none).
    void notify(Session &session, const QString &method, const QJsonObject &params);
    /// @brief Sends a notification that belongs to the request @p requestKey: on its answer
    ///        if the session has progressOnRequest (dropped once answered), otherwise as
    ///        notify() does (design 0118).
    void notifyRequest(Session &session, const QString &requestKey, const QString &method,
                       const QJsonObject &params);
    /// @brief Whether a connection with @p pending bytes not yet read by its client is above
    ///        limits.maxPendingWriteBytes: no more requests from it, no notifications to it.
    bool aboveWriteMark(qint64 pending) const;
    /// @brief Whether such a connection has drained enough (to half the mark) to go on.
    bool belowResumeMark(qint64 pending) const;
    /// @brief The log notification telling session @p id that @p dropped notifications were
    ///        dropped, or an empty object if it doesn't receive warnings.
    QJsonObject droppedNotice(const QString &id, qint64 dropped) const;
    /// @brief Queues a list_changed notification, coalescing bursts of changes.
    void scheduleListChanged(const QString &method);
    /// @brief list_changed methods waiting to be sent, each with the number of its latest
    ///        change (sessions' thread).
    QHash<QString, quint64> pendingListChanged;
    /// @brief Changes to the lists so far, counted when each is scheduled (any thread): a
    ///        session or listen that began after a change has the list with it already.
    std::atomic<quint64> listChanges = 0;

    /// @brief Handles a notification (initialized, cancelled; others are ignored).
    void handleNotification(Session &session, const QString &method, const QJsonObject &params);
    /// @brief Handles a request answered at once (everything but tools/call). @return The full response.
    QJsonObject handleRequest(Session &session, const QString &method, const QJsonValue &id,
                              const QJsonObject &params);
    /// @brief Handles initialize: negotiates the version and records the client.
    QJsonObject handleInitialize(Session &session, const QJsonObject &params) const;
    /// @brief Handles tools/call: checks the tool and the arguments against the catalog,
    ///        creates the call, and starts it with startToolCall().
    void handleToolsCall(const SessionPtr &session, const QJsonValue &id, const QJsonObject &params,
                         const ReplyFunction &reply) const;
    /// @brief For a call to app_handover before an application without Qt GUI has added it
    ///        (design 0198): checks every kLateToolPollMs on the sessions' thread until the
    ///        catalog has it, then handles the call, or until @p deadlineMs, then refuses it.
    void waitForLateTool(const std::weak_ptr<Session> &session, const QJsonValue &id,
                         const QJsonObject &params, const ReplyFunction &reply,
                         qint64 deadlineMs) const;
    /// @brief Sets how long a call waits for app_handover (design 0198), 5 s unless a test
    ///        makes it shorter.
    SONDE_CORE_EXPORT static void setLateToolWaitForTests(std::chrono::milliseconds wait);
    /// @brief Runs the handler of @p call on the server's thread: looks it up in the
    ///        registry (the tool may have gone since the catalog was read) and creates
    ///        the call's context. Does nothing for a call cancelled meanwhile.
    void startToolCall(const std::shared_ptr<ToolCallPrivate> &call) const;
    /// @brief Whether the several-matches note for spec part @p part, which chose object
    ///        @p chosen, is news to session @p sessionId: not given before, or given when it
    ///        chose another object. Remembers it (design 0100). The server's thread.
    bool noteIsNew(const QString &sessionId, const QString &part, const QString &chosen) const;
    /// @brief Most sessions noteIsNew() remembers.
    static constexpr qsizetype kMaxNotedSessions = 1000;
    /// @brief The object each spec part chose when its several-matches note was last
    ///        given, by session. Only on the server's thread.
    mutable QHash<QString, QHash<QString, QString>> matchNotesGiven;
    /// @brief Answers resources/read: on this thread for a thread-safe resource,
    ///        otherwise from the server's thread, with the start timeout.
    void startResourceRead(const QJsonValue &id, const QJsonObject &params,
                           const ReplyFunction &reply);
    /// @brief Handles resources/read and returns the full response.
    QJsonObject handleResourcesRead(const QJsonValue &id, const QJsonObject &params) const;
    /// @brief The resources/read response for @p contents of the resource @p definition.
    static QJsonObject resourceResponse(const QJsonValue &id, const ResourceDefinition &definition,
                                        const ResourceContents &contents);

    // --- tools held while the user has control (design 0048) ------------------------
    /// @brief Refuses calls to @p names with @p why until called again with other names
    ///        (none, to release them). Server's thread.
    SONDE_CORE_EXPORT void holdTools(const QSet<QString> &names, const QString &why);
    QSet<QString> heldTools; ///< Tools refused for now (server's thread).
    QString heldWhy; ///< What a held tool answers (server's thread).

    // --- events (events.cpp)

    QList<QPointer<EventSource>> sources; ///< Added event sources (server's thread).

    // --- Stack samples during stalls (design 0016) ----------------------------------
    /// @brief Starts or stops the stack samples of the stalls sources, as the setting, the
    ///        environment and listening say. Server's thread.
    void updateStackSampling();
    /// @brief Tells the event sources whether their events get stacks (design 0150).
    void updateEventStacks();
    /// @brief The samplers that are running, and why there are none if so; any thread.
    std::pair<std::vector<std::shared_ptr<Detail::StackSampler>>, QString> stackSamplers() const;
    /// @brief The app_status lines and fields about stack samples; any thread.
    void describeStackSampling(QString &text, QJsonObject &fields, bool stacksInText) const;

    StackSampling stackSampling = StackSampling::DuringStalls; ///< setStackSampling().
    QList<QPointer<StallEventSource>> stallSources; ///< The stalls sources added (server's thread).
    /// @brief The stalls that the stalls sources living on this thread owe an event for
    ///        (design 0189). On the server's thread.
    QList<StallEventSourcePrivate::OwedStall> owedStalls() const;
    mutable std::mutex samplersMutex; ///< Guards samplers and samplingNote.
    std::vector<std::shared_ptr<Detail::StackSampler>> samplers; ///< Running, for app_status.
    QString samplingNote; ///< Why no sampler runs, if none does.
    /// @brief The buffer; shared with the sources' connections, which may outlive us
    ///        briefly on other threads.
    std::shared_ptr<EventBuffer> eventBuffer = std::make_shared<EventBuffer>();
    /// @brief The session trace `SONDE_TRACE` asks for, or nullptr (design 0056).
    std::shared_ptr<Detail::Trace> trace{ Detail::Trace::fromEnvironment() };
    /// @brief events:// URIs with unsent updates (sessions' thread).
    QSet<QString> dirtyEventResources;
    bool eventResourcesScheduled = false; ///< Whether their throttle timer runs (sessions' thread).

    /// @brief Server::notifyResourceUpdated(), from any thread: the notifications are sent on
    ///        the sessions' thread.
    void notifyResourceUpdated(const QString &uri);
    /// @brief Server::sendLogMessage(), from any thread: the notifications are sent on the
    ///        sessions' thread.
    void sendLogMessage(LogLevel level, const QString &logger, const QJsonValue &data);

    /// @brief The flush: sends what the buffer has pending, on the sessions' thread.
    void flushEvents();
    /// @brief (Re)registers event_read/event_wait with the current source list.
    void registerEventTools();
    /// @brief The event_read tool.
    ToolResult eventsRead(const QJsonObject &args) const;
    /// @brief The event_wait tool: answers from the buffer, or registers a Waiter with a timeout.
    void eventsWait(const ToolCall &call) const;
    /// @brief Matching events from the buffer. Thread-safe.
    /// @param filter The filter.
    /// @param limit Maximum number of events.
    /// @param newest Take the newest matches (otherwise the oldest after filter.since).
    /// @return The events, oldest first.
    QList<Event> queryEvents(const EventFilter &filter, int limit, bool newest) const
    {
        return eventBuffer->query(filter, limit, newest);
    }
    /// @brief One Event::toLine() per line.
    static QString formatEvents(const QList<Event> &list);
    /// @brief Events as JSON objects, for structured results (design 0040).
    static QJsonArray eventsJson(const QList<Event> &list);
    /// @brief Sequence number of the newest event so far (0 if none).
    quint64 lastSequence() const { return eventBuffer->lastSequence(); }
};

/// @brief MCP Streamable HTTP transport on a QTcpServer (httptransport.cpp).
class HttpTransport : public QObject
{
public:
    /// @brief Creates the transport for @p server (not listening yet), whose sessions get
    ///        @p profile.
    HttpTransport(ServerPrivate *server, ToolProfile profile);
    /// @brief The profile its sessions get (design 0081).
    ToolProfile profile() const { return m_profile; }
    /// @brief Closes all connections; sessions lose their streams.
    ~HttpTransport() override;

    /// @brief Starts listening. @return Whether it succeeded.
    bool listen(const QHostAddress &address, quint16 port, const QString &path);
    /// @brief The bound port.
    quint16 port() const;
    /// @brief The bound address.
    QHostAddress address() const;
    /// @brief The endpoint path.
    QString path() const { return m_path; }
    /// @brief Sets the required bearer token (empty disables auth).
    void setAuthToken(const QString &token) { m_token = token; }
    /// @brief Closes the SSE stream of an ended session.
    void sessionEnded(const QString &id);
    /// @brief Follows ServerPrivate::limits after Server::setLimits().
    void applyLimits();

private:
    using Request = Http::Request; ///< A parsed HTTP request.
    struct Connection;
    struct PendingPost;
    /// @brief Accepts pending connections.
    void onNewConnection();
    /// @brief Forgets a closed connection: cancels its 2026-07-28 request, and ends the GET
    ///        streams it carried.
    void onDisconnected(QTcpSocket *socket);
    /// @brief Parses buffered requests on @p socket and dispatches complete ones.
    void onReadyRead(QTcpSocket *socket);
    /// @brief Goes on with a connection held above the write mark, once it has drained, and
    ///        reports dropped notifications on a stream.
    void onBytesWritten(QTcpSocket *socket);
    /// @brief Writes @p message as a server-sent event, at once.
    void writeEvent(QTcpSocket *socket, const QJsonObject &message);
    /// @brief Applies origin/auth/path checks and routes by method.
    void handleRequest(QTcpSocket *socket, const Request &request);
    /// @brief Handles POST: JSON-RPC messages, answered when all requests complete.
    void handlePost(QTcpSocket *socket, const Request &request);
    /// @brief Handles a 2026-07-28 POST: one message, no session (design 0073, phase 2).
    void handleModernPost(QTcpSocket *socket, const Request &request, const QJsonObject &message);
    /// @brief The HeaderMismatch error for a 2026-07-28 request whose MCP-Protocol-Version,
    ///        Mcp-Method or Mcp-Name header is missing or differs from @p message, or an
    ///        empty object.
    static QJsonObject headerMismatch(const Request &request, const QJsonObject &message);
    /// @brief Writes the answer to a 2026-07-28 request: the last event of its stream, or a
    ///        plain response if it never streamed; then ends its sessionless session.
    void finishModern(QTcpSocket *socket, const Request &request, const QString &sessionId,
                      const QJsonObject &response);
    /// @brief Turns the answer to @p socket's POST into a server-sent-event stream, if it
    ///        isn't one yet: called at a 2026-07-28 request's first notification, or a
    ///        session call's first progress (design 0118).
    void startAnswerStream(QTcpSocket *socket, const Request &request);
    /// @brief Where a notification that belongs to the request @p socket is answering goes:
    ///        its answer, which turns into a stream at the first. @p head is the request,
    ///        without its body.
    NotifyFunction answerStreamWriter(QTcpSocket *socket, const Request &head);
    /// @brief The messages in a POST body (@p batch set if it was an array), or std::nullopt after writing an error.
    std::optional<QList<QJsonObject>> parseMessages(QTcpSocket *socket, const Request &request,
                                                    bool *batch);
    /// @brief The session a POST belongs to (a new one for initialize), or nullptr after writing an error.
    SessionPtr sessionFor(QTcpSocket *socket, const Request &request,
                          const QList<QJsonObject> &messages, bool *isInitialize);
    /// @brief Dispatches the messages of a POST and writes the response once every request is answered.
    void dispatchPost(QTcpSocket *socket, const Request &request, const SessionPtr &session,
                      const QList<QJsonObject> &messages, bool batch, bool isInitialize);
    /// @brief Takes the answer @p response to the request at @p index of a session's POST:
    ///        written at once if the answer is a stream, and the POST completed with the last.
    void postAnswered(QTcpSocket *socket, const std::shared_ptr<PendingPost> &pending,
                      qsizetype index, const QJsonObject &response);
    /// @brief Ends a session's POST whose requests are all answered: the rest of its stream
    ///        and the connection, or the JSON answer (design 0118).
    void completePost(QTcpSocket *socket, const std::shared_ptr<PendingPost> &pending);
    /// @brief Writes the response to a POST whose requests are all answered, then resumes reading.
    void finishPost(QTcpSocket *socket, const Request &request, const QByteArray &body,
                    const QList<QPair<QByteArray, QByteArray>> &headers, int status = 200);
    /// @brief Handles GET: opens the session's server-sent-events stream.
    void handleGet(QTcpSocket *socket, const Request &request);
    /// @brief Writes a complete HTTP response (with CORS headers for allowed origins).
    void writeResponse(QTcpSocket *socket, int status, const QByteArray &body,
                       const QByteArray &contentType,
                       const QList<QPair<QByteArray, QByteArray>> &headers, const Request &request);
    /// @brief Writes a JSON-RPC error object as the response body.
    void writeJsonRpcError(QTcpSocket *socket, int status, int code, const QString &message,
                           const Request &request);
    /// @brief Whether a browser Origin is acceptable (localhost only, against DNS rebinding).
    bool originAllowed(const QByteArray &origin) const;
    /// @brief Ends HTTP sessions that have been idle too long.
    void expireSessions();
    /// @brief Closes connections whose request has taken too long, or that sat idle too long.
    void expireConnections();

    ServerPrivate *d; ///< Server implementation.
    ToolProfile m_profile; ///< The profile its sessions get.
    QTcpServer *m_server = nullptr; ///< Listening socket.
    QString m_path; ///< Endpoint path.
    QString m_token; ///< Required bearer token.
    QHash<QTcpSocket *, std::shared_ptr<Connection>>
            m_connections; ///< Per-connection parser state.
    QHash<QString, QPointer<QTcpSocket>> m_streams; ///< SSE socket per session id.
    QTimer m_pingTimer; ///< Keeps SSE streams alive.
    QTimer m_expiryTimer; ///< Runs expireSessions().
    QTimer m_connectionTimer; ///< Runs expireConnections().
};

/// @brief Newline-delimited JSON-RPC over a QLocalServer (localtransport.cpp).
class LocalTransport : public QObject
{
public:
    /// @brief Creates the transport for @p server (not listening yet), whose sessions get
    ///        @p profile.
    LocalTransport(ServerPrivate *server, ToolProfile profile);
    /// @brief The profile its sessions get (design 0081).
    ToolProfile profile() const { return m_profile; }
    /// @brief Ends all local sessions and closes their sockets.
    ~LocalTransport() override;

    /// @brief Starts listening on @p name. @return Whether it succeeded.
    bool listen(const QString &name);
    /// @brief The full socket path or pipe name.
    QString fullServerName() const;
    /// @brief The name passed to listen().
    QString serverName() const;
    /// @brief Closes the connection that carries session @p id, once what was written to
    ///        it has been sent.
    void closeSession(const QString &id);

private:
    struct Connection;
    /// @brief Accepts connections; each becomes a session.
    void onNewConnection();
    /// @brief Goes on with a connection held above the write mark, once it has drained.
    void onBytesWritten(const std::shared_ptr<Connection> &conn);
    /// @brief Buffers what arrived on @p conn and queues handleLines().
    void onReadyRead(const std::shared_ptr<Connection> &conn);
    /// @brief Takes each complete line out of @p conn's buffer and handles it.
    void handleLines(const std::shared_ptr<Connection> &conn);
    /// @brief Handles one line: a JSON-RPC message or a legacy batch.
    void handleLine(const std::shared_ptr<Connection> &conn, const QByteArray &line);
    /// @brief Handles a legacy (2025-03-26) batch, answering with one array line.
    void handleBatch(const std::shared_ptr<Connection> &conn, const SessionPtr &session,
                     const QJsonArray &batch);
    /// @brief Once listening: forgets a refusal, and leaves the record that marks the socket
    ///        as Sonde's (design 0136).
    void listening();

    ServerPrivate *d; ///< Server implementation.
    ToolProfile m_profile; ///< The profile its sessions get.
    QLocalServer *m_server = nullptr; ///< Listening socket.
    QString m_marked; ///< The socket whose record this transport wrote, or empty.
};

} // namespace Sonde
