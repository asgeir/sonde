/// @file dispatch.cpp
/// @brief ServerPrivate's JSON-RPC dispatch: requests and notifications, initialize, tools/call with argument validation, resources, and the published catalog.

#include "server_p.h"
#include <sonde/objecttree.h>
#include "log_p.h"

#include "objectnames_p.h"
#include "objectspec_p.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QJsonDocument>
#include <QtCore/QTimer>

#include <algorithm>
#include <atomic>
#include <cmath>

namespace Sonde {

/// @brief Protocol versions this server speaks, newest first.
static const QStringList &supportedProtocolVersions()
{
    // Newest first. The Streamable HTTP transport requires 2025-03-26+, but
    // older clients can still talk to us over the local socket.
    static const QStringList versions{
        QStringLiteral("2025-11-25"),
        QStringLiteral("2025-06-18"),
        QStringLiteral("2025-03-26"),
        QStringLiteral("2024-11-05"),
    };
    return versions;
}

// ---------------------------------------------------------------------------
// JSON-RPC helpers
// ---------------------------------------------------------------------------

namespace JsonRpc {

QJsonObject result(const QJsonValue &id, const QJsonValue &result)
{
    return QJsonObject{ { QStringLiteral("jsonrpc"), QStringLiteral("2.0") },
                        { QStringLiteral("id"), id },
                        { QStringLiteral("result"), result } };
}

QJsonObject error(const QJsonValue &id, int code, const QString &message, const QJsonValue &data)
{
    QJsonObject err{ { QStringLiteral("code"), code }, { QStringLiteral("message"), message } };
    if (!data.isUndefined() && !data.isNull())
        err.insert(QStringLiteral("data"), data);
    return QJsonObject{ { QStringLiteral("jsonrpc"), QStringLiteral("2.0") },
                        { QStringLiteral("id"),
                          id.isUndefined() ? QJsonValue(QJsonValue::Null) : id },
                        { QStringLiteral("error"), err } };
}

QJsonObject notification(const QString &method, const QJsonObject &params)
{
    QJsonObject o{ { QStringLiteral("jsonrpc"), QStringLiteral("2.0") },
                   { QStringLiteral("method"), method } };
    if (!params.isEmpty())
        o.insert(QStringLiteral("params"), params);
    return o;
}

bool isRequest(const QJsonObject &message)
{
    return message.contains(QStringLiteral("method")) && message.contains(QStringLiteral("id"));
}

bool expectsResponse(const QJsonObject &message)
{
    return message.contains(QStringLiteral("id")) && !message.contains(QStringLiteral("result"))
            && !message.contains(QStringLiteral("error"));
}

} // namespace JsonRpc

QString requestKey(const QJsonValue &id)
{
    return QString::fromUtf8(QJsonDocument(QJsonArray{ id }).toJson(QJsonDocument::Compact));
}

/// @brief Whether @p d is a whole number. Checked without converting to an integer
///        type, which would be undefined behaviour for values out of its range.
static bool isWholeNumber(double d)
{
    return std::isfinite(d) && std::trunc(d) == d;
}

/// @brief Whether @p v is a JSON value of JSON Schema type @p type.
static bool hasSchemaType(const QJsonValue &v, const QString &type)
{
    if (type == QLatin1StringView("string"))
        return v.isString();
    if (type == QLatin1StringView("number"))
        return v.isDouble();
    if (type == QLatin1StringView("integer"))
        return v.isDouble() && isWholeNumber(v.toDouble());
    if (type == QLatin1StringView("boolean"))
        return v.isBool();
    if (type == QLatin1StringView("array"))
        return v.isArray();
    if (type == QLatin1StringView("object"))
        return v.isObject();
    return false;
}

/// @brief The first argument the schema doesn't list, as an error message, or an empty string.
///
/// Unlike JSON Schema, an argument the schema's "properties" doesn't list is an error
/// unless "additionalProperties" allows it (true or a schema): a misspelt argument would
/// otherwise be dropped without a word. A schema with no "properties" accepts anything.
static QString unknownArgument(const QJsonObject &schema, const QJsonObject &args)
{
    const QJsonValue additional = schema.value(QStringLiteral("additionalProperties"));
    const bool closed = schema.contains(QStringLiteral("properties"))
            && !(additional.isBool() && additional.toBool()) && !additional.isObject();
    if (!closed)
        return { };
    const QJsonObject props = schema.value(QStringLiteral("properties")).toObject();
    for (auto it = args.begin(); it != args.end(); ++it) {
        if (props.contains(it.key()))
            continue;
        if (props.isEmpty()) {
            return QStringLiteral("unknown argument '%1': this tool takes no arguments")
                    .arg(it.key());
        }
        return QStringLiteral("unknown argument '%1' (the arguments are: %2)")
                .arg(it.key(), props.keys().join(QLatin1StringView(", ")));
    }
    return { };
}

/// @brief Checks one argument against its property schema (type and enum). @return An error message, or empty.
static QString checkArgument(const QString &name, const QJsonValue &v, const QJsonObject &prop)
{
    QStringList types;
    const QJsonValue t = prop.value(QStringLiteral("type"));
    if (t.isString()) {
        types << t.toString();
    } else {
        for (const auto &tv : t.toArray())
            types << tv.toString();
    }
    const bool typeOk = types.isEmpty()
            || std::any_of(types.cbegin(), types.cend(),
                           [&v](const QString &type) { return hasSchemaType(v, type); });
    if (!typeOk) {
        return QStringLiteral("argument '%1' must be of type %2")
                .arg(name, types.join(QLatin1StringView(" or ")));
    }

    const QJsonArray allowed = prop.value(QStringLiteral("enum")).toArray();
    if (!allowed.isEmpty() && !allowed.contains(v)) {
        QStringList names;
        for (const auto &a : allowed)
            names << a.toVariant().toString();
        return QStringLiteral("argument '%1' must be one of: %2")
                .arg(name, names.join(QLatin1StringView(", ")));
    }
    return { };
}

/// @brief Minimal JSON Schema check: unknown arguments, required properties, and
///        the type and enum of each argument. Enough to give the model a useful
///        error before a handler sees bad input.
/// @return An error message, or an empty string if the arguments are acceptable.
static QString validateArguments(const QJsonObject &schema, const QJsonObject &args)
{
    if (QString error = unknownArgument(schema, args); !error.isEmpty())
        return error;

    const QJsonArray required = schema.value(QStringLiteral("required")).toArray();
    for (const auto &r : required) {
        if (!args.contains(r.toString()))
            return QStringLiteral("missing required argument '%1'").arg(r.toString());
    }

    const QJsonObject props = schema.value(QStringLiteral("properties")).toObject();
    for (auto it = args.begin(); it != args.end(); ++it) {
        const QJsonObject prop = props.value(it.key()).toObject();
        if (prop.isEmpty() || it.value().isNull())
            continue; // undescribed, or explicit null meaning "not given"
        if (QString error = checkArgument(it.key(), it.value(), prop); !error.isEmpty())
            return error;
    }
    return { };
}

// ---------------------------------------------------------------------------
// ServerPrivate: dispatch
// ---------------------------------------------------------------------------

void ServerPrivate::handleMessage(const SessionPtr &session, const QJsonObject &message,
                                  const ReplyFunction &untracedReply)
{
    session->lastActivity.restart();
    // SONDE_TRACE: each request and its reply, whenever and from wherever it comes (0056).
    ReplyFunction reply = untracedReply;
    if (trace) {
        trace->request(session->id, message);
        if (untracedReply) {
            reply = [t = trace, id = session->id, untracedReply](const QJsonObject &response) {
                if (!response.isEmpty()) // empty: cancelled, nothing is sent
                    t->reply(id, response);
                untracedReply(response);
            };
        }
    }
    const QString method = message.value(QStringLiteral("method")).toString();
    const QJsonValue id = message.value(QStringLiteral("id"));
    const QJsonObject params = message.value(QStringLiteral("params")).toObject();

    // Classify exactly as the transports do (JsonRpc::expectsResponse), since they
    // decide whether a reply function is passed at all.
    if (!JsonRpc::expectsResponse(message)) {
        // A notification, or a response to a server->client request (we never
        // send any; ignored, even if it also carries a "method").
        if (!message.contains(QStringLiteral("id")) && !method.isEmpty())
            handleNotification(*session, method, params);
        return;
    }
    if (!reply)
        return; // defensive: a request with nowhere to send the answer
    if (method.isEmpty()) {
        reply(JsonRpc::error(id, JsonRpc::InvalidRequest,
                             QStringLiteral("Invalid JSON-RPC message")));
        return;
    }
    // MCP 2026-07-28 has no handshake: its requests carry their version (design 0073).
    if (isModernRequest(method, params)) {
        handleModernRequest(session, method, id, params, reply);
        return;
    }
    // MCP requires initialize first, and a client waiting for approval gets nothing else
    // either (design 0033).
    if (session->admission != Session::Admission::Admitted
        && method != QLatin1StringView("initialize") && method != QLatin1StringView("ping")) {
        reply(JsonRpc::error(
                id, JsonRpc::NotAdmitted,
                session->admission == Session::Admission::Waiting
                        ? QStringLiteral("The application hasn't approved this client yet: "
                                         "wait for the answer to initialize")
                        : QStringLiteral("Send initialize first")));
        return;
    }
    if (method == QLatin1StringView("initialize")) {
        handleInitializeRequest(session, id, params, reply); // may answer later
        return;
    }
    route(session, method, id, params, reply);
}

void ServerPrivate::route(const SessionPtr &session, const QString &method, const QJsonValue &id,
                          const QJsonObject &params, const ReplyFunction &reply)
{
    if (method == QLatin1StringView("tools/call")) {
        handleToolsCall(session, id, params, reply); // may answer later
        return;
    }
    if (method == QLatin1StringView("resources/read")
        || currentCatalog()->methods.contains(method)) {
        startCounted(session, method, id, params, reply); // may answer later
        return;
    }
    reply(handleRequest(*session, method, id, params));
}

namespace {

/// @brief The one tool an application adds after it listens, when its thread sets up its
///        turns (design 0198).
constexpr QLatin1StringView kLateTool{ "app_handover" };
/// @brief How often a call waiting for it checks, in ms.
constexpr int kLateToolPollMs = 50;
/// @brief How long a call waits for kLateTool, in ms; tests make it shorter.
std::atomic<int> &lateToolWait()
{
    static std::atomic<int> wait{ 5000 };
    return wait;
}

/// @brief How long a call waits for kLateTool, in ms.
qint64 lateToolWaitMs()
{
    return lateToolWait().load();
}

/// @brief Answers a resource read or one of Sonde's own methods, and takes it off its
///        session's count of requests in flight (design 0074).
struct CountedReply
{
    std::weak_ptr<Session> session; ///< Whose count it is.
    ReplyFunction reply; ///< The answer's way out.

    /// @brief Takes the request off the count, then answers it.
    void operator()(const QJsonObject &response) const
    {
        if (const auto s = session.lock())
            --s->otherRequestsInFlight;
        reply(response);
    }
};

} // namespace

void ServerPrivate::startCounted(const SessionPtr &session, const QString &method,
                                 const QJsonValue &id, const QJsonObject &params,
                                 const ReplyFunction &reply)
{
    // Both may wait for the server's thread, so they count with the tool calls.
    if (requestsInFlight(*session) >= limits.maxConcurrentToolCalls) {
        reply(JsonRpc::error(id, JsonRpc::InternalError, tooManyInFlight()));
        return;
    }
    ++session->otherRequestsInFlight;
    const ReplyFunction counted = CountedReply{ session, reply };
    if (method == QLatin1StringView("resources/read")) {
        startResourceRead(id, params, counted);
    } else {
        startMethod(method, id, params, counted); // answers from the server's thread
    }
}

void ServerPrivate::addMethod(const QString &methodName, MethodHandler handler)
{
    ownMethods.emplace(methodName, std::move(handler)); // insert() would copy it
    publishCatalog();
}

QString ServerPrivate::tooManyInFlight() const
{
    return QStringLiteral("Too many tool calls in progress (limit %1, resource reads included); "
                          "wait for some to finish")
            .arg(limits.maxConcurrentToolCalls);
}

void ServerPrivate::startMethod(const QString &method, const QJsonValue &id,
                                const QJsonObject &params, const ReplyFunction &reply)
{
    // Exactly one of the handler (0 -> 1) and the start timeout (0 -> 2) answers, as for
    // resource reads: a blocked server's thread doesn't hold the request for ever (0074).
    const auto state = std::make_shared<std::atomic<int>>(0);
    if (ioThread && limits.guiResponseTimeout > std::chrono::milliseconds::zero()) {
        QTimer::singleShot(limits.guiResponseTimeout, ioObject(), [this, id, method, reply, state] {
            int waiting = 0;
            if (state->compare_exchange_strong(waiting, 2)) {
                reply(JsonRpc::error(
                        id, JsonRpc::InternalError,
                        notRespondingMessage(QStringLiteral("running %1").arg(method))));
            }
        });
    }
    // The analyzer loses track of a std::function inside another (libc++'s __f_), here the
    // counted reply (design 0074) inside the posted call.
    // NOLINTBEGIN(clang-analyzer-cplusplus.NewDeleteLeaks)
    homeLink->run([this, method, id, params, reply, state, io = ioLink] {
        int waiting = 0;
        if (!state->compare_exchange_strong(waiting, 1)) {
            return; // answered by the start timeout
        }
        const auto handler = ownMethods.constFind(method);
        const QJsonObject response = handler == ownMethods.cend()
                ? JsonRpc::error(id, JsonRpc::MethodNotFound,
                                 QStringLiteral("Method not found: %1").arg(method))
                : [&] {
                      const Expected<QJsonObject> result = (*handler)(params);
                      return result
                              ? JsonRpc::result(id, *result)
                              : JsonRpc::error(id, JsonRpc::InvalidParams, result.error().message);
                  }();
        Detail::deliverQueuedLogLines(); // its log before its reply (design 0110)
        io->run([reply, response] { reply(response); });
    });
    // NOLINTEND(clang-analyzer-cplusplus.NewDeleteLeaks)
}

void ServerPrivate::startResourceRead(const QJsonValue &id, const QJsonObject &params,
                                      const ReplyFunction &reply)
{
    const auto snapshot = currentCatalog();
    if (const auto r = snapshot->threadSafeResources.constFind(
                params.value(QStringLiteral("uri")).toString());
        r != snapshot->threadSafeResources.cend()) {
        // Read right here, on the sessions' thread, whatever the server's thread is doing.
        reply(resourceResponse(id, r->first, r->second(r->first.uri)));
        return;
    }
    // Other readers belong to the server's thread, like tool handlers: read there,
    // answer here (both inline in ServerThread mode, so it is answered at once).
    // The states are ReadInFlight's: exactly one of the reader, the start timeout and
    // the early answer (design 0058) gets to answer.
    const auto state = std::make_shared<std::atomic<int>>(0);
    const auto times = std::make_shared<ReadInFlight::Times>();
    const QString uri = params.value(QStringLiteral("uri")).toString();
    if (ioThread)
        readsInFlight.append({ state, uri, id, reply, times });
    // As in startMethod(): a std::function inside another, which the analyzer loses track of.
    // NOLINTBEGIN(clang-analyzer-cplusplus.NewDeleteLeaks)
    auto read = [this, id, params, reply, state, times, uri, io = ioLink, late = lateCalls,
                 main = mainCalls] {
        const qint64 began = nowMs();
        times->startedAtMs = began; // before the state, which the early answer reads first
        int waiting = 0;
        if (!state->compare_exchange_strong(waiting, 1))
            return;
        QJsonObject response;
        {
            const Detail::MainThreadCalls::Scope noted(main, QStringLiteral("reading ") + uri);
            response = handleResourcesRead(id, params);
        }
        int reading = 1;
        if (state->compare_exchange_strong(reading, 4)) {
            Detail::deliverQueuedLogLines(); // its log before its reply (design 0110)
            io->run([reply, response] { reply(response); });
            return;
        }
        // Answered early while it read: noted for the stalls event instead.
        const QString error = response.value(QStringLiteral("error"))
                                      .toObject()
                                      .value(QStringLiteral("message"))
                                      .toString();
        late->add({ QStringLiteral("reading ") + uri, times->answeredAtMs - began, nowMs() - began,
                    error.isEmpty() ? QStringLiteral("read") : QStringLiteral("error: ") + error });
    };
    // Names of other threads' new objects first, as for a tool call (design 0119).
    homeLink->run([this, read = std::move(read), posted = nowMs()] {
        if (!waitForNames(posted, read))
            read();
    });
    // NOLINTEND(clang-analyzer-cplusplus.NewDeleteLeaks)
    if (ioThread && limits.guiResponseTimeout > std::chrono::milliseconds::zero()) {
        QTimer::singleShot(limits.guiResponseTimeout, ioObject(), [this, id, uri, reply, state] {
            int waiting = 0;
            if (state->compare_exchange_strong(waiting, 2)) {
                reply(JsonRpc::error(id, JsonRpc::InternalError,
                                     notRespondingMessage(QStringLiteral("reading %1").arg(uri))));
            }
        });
    }
}

void ServerPrivate::handleNotification(Session &session, const QString &method,
                                       const QJsonObject &params)
{
    if (method == QLatin1StringView("notifications/initialized")) {
        session.initialized = true;
    } else if (method == QLatin1StringView("notifications/cancelled")) {
        const QString key = requestKey(params.value(QStringLiteral("requestId")));
        if (const auto call = session.activeCalls.value(key).lock())
            call->cancel();
        // The client ends a subscriptions/listen this way; it gets no answer.
        if (const auto listen = session.listens.take(key); listen.reply)
            listen.reply(QJsonObject());
        // And an events/stream (design 0075): delivery stops, and its heartbeat with it.
        if (const auto stream = session.streams.take(key); stream.reply)
            stream.reply(QJsonObject());
    }
}

QJsonObject ServerPrivate::handleRequest(Session &session, const QString &method,
                                         const QJsonValue &id, const QJsonObject &params)
{
    using Handler = std::function<QJsonValue(ServerPrivate *, Session &, const QJsonObject &)>;
    const auto empty = [](ServerPrivate *, Session &, const QJsonObject &) -> QJsonValue {
        return QJsonObject();
    };
    static const QHash<QString, Handler> handlers{
        { QStringLiteral("ping"), empty },
        { QStringLiteral("tools/list"),
          [](ServerPrivate *d, Session &s, const QJsonObject &p) -> QJsonValue {
              const auto c = d->currentCatalog();
              const QJsonArray &listed = c->toolsList.at(profileSlot(s.profile));
              // Asked for by a client that narrows itself to a profile (sonde bridge
              // --profile): each tool's, which costs the other sessions nothing (design 0081).
              if (!p.value(QStringLiteral("_meta"))
                           .toObject()
                           .value(QStringLiteral("sonde/profiles"))
                           .toBool()) {
                  return QJsonObject{ { QStringLiteral("tools"), listed } };
              }
              QJsonArray marked;
              for (const auto &t : listed) {
                  QJsonObject tool = t.toObject();
                  QJsonObject meta = tool.value(QStringLiteral("_meta")).toObject();
                  meta.insert(QStringLiteral("sonde/profile"),
                              toolProfileName(c->toolProfiles.value(
                                      tool.value(QStringLiteral("name")).toString())));
                  tool.insert(QStringLiteral("_meta"), meta);
                  marked.append(tool);
              }
              return QJsonObject{ { QStringLiteral("tools"), marked } };
          } },
        { QStringLiteral("resources/list"),
          [](ServerPrivate *d, Session &, const QJsonObject &) -> QJsonValue {
              return QJsonObject{ { QStringLiteral("resources"),
                                    d->currentCatalog()->resourcesList } };
          } },
        { QStringLiteral("resources/templates/list"),
          [](ServerPrivate *d, Session &, const QJsonObject &) -> QJsonValue {
              return QJsonObject{ { QStringLiteral("resourceTemplates"),
                                    d->currentCatalog()->resourceTemplatesList } };
          } },
        { QStringLiteral("resources/subscribe"),
          [](ServerPrivate *, Session &s, const QJsonObject &p) -> QJsonValue {
              s.subscriptions.insert(p.value(QStringLiteral("uri")).toString());
              return QJsonObject();
          } },
        { QStringLiteral("resources/unsubscribe"),
          [](ServerPrivate *, Session &s, const QJsonObject &p) -> QJsonValue {
              s.subscriptions.remove(p.value(QStringLiteral("uri")).toString());
              return QJsonObject();
          } },
        { QStringLiteral("logging/setLevel"),
          [](ServerPrivate *, Session &s, const QJsonObject &p) -> QJsonValue {
              const auto level = logLevelFromName(p.value(QStringLiteral("level")).toString());
              if (!level)
                  return QJsonValue::Undefined; // invalid params
              s.logLevel = *level;
              return QJsonObject();
          } },
    };

    const auto it = handlers.constFind(method);
    if (it == handlers.cend()) {
        return JsonRpc::error(id, JsonRpc::MethodNotFound,
                              QStringLiteral("Method not found: %1").arg(method));
    }
    const QJsonValue result = (*it)(this, session, params);
    if (result.isUndefined()) {
        return JsonRpc::error(id, JsonRpc::InvalidParams,
                              QStringLiteral("Invalid parameters for %1").arg(method));
    }
    return JsonRpc::result(id, result);
}

QJsonObject ServerPrivate::handleInitialize(Session &session, const QJsonObject &params) const
{
    const QString requested = params.value(QStringLiteral("protocolVersion")).toString();
    const QStringList &supported = supportedProtocolVersions();
    session.protocolVersion = supported.contains(requested) ? requested : supported.first();
    session.clientInfo = params.value(QStringLiteral("clientInfo")).toObject();
    session.clientCapabilities = params.value(QStringLiteral("capabilities")).toObject();

    const QJsonObject capabilities{
        { QStringLiteral("tools"), QJsonObject{ { QStringLiteral("listChanged"), true } } },
        { QStringLiteral("resources"),
          QJsonObject{ { QStringLiteral("subscribe"), true },
                       { QStringLiteral("listChanged"), true } } },
        { QStringLiteral("logging"), QJsonObject() },
    };
    const auto c = currentCatalog();
    QJsonObject result{
        { QStringLiteral("protocolVersion"), session.protocolVersion },
        { QStringLiteral("capabilities"), capabilities },
        { QStringLiteral("serverInfo"),
          QJsonObject{ { QStringLiteral("name"), c->name },
                       { QStringLiteral("version"), c->version } } },
    };
    putInstructions(result, session.profile);
    return result;
}

void ServerPrivate::handleToolsCall(const SessionPtr &session, const QJsonValue &id,
                                    const QJsonObject &params, const ReplyFunction &reply) const
{
    const QString toolName = params.value(QStringLiteral("name")).toString();
    const auto c = currentCatalog();
    const auto it = c->tools.constFind(toolName);
    if (it == c->tools.cend()) {
        // An application without Qt GUI adds app_handover when its thread sets up its turns,
        // which may come after it listens: wait for it a little (design 0198).
        if (toolName == kLateTool) {
            waitForLateTool(session, id, params, reply, nowMs() + lateToolWaitMs());
            return;
        }
        reply(JsonRpc::error(id, JsonRpc::InvalidParams,
                             QStringLiteral("Unknown tool: %1").arg(toolName)));
        return;
    }
    // A tool the session's profile doesn't list: an error that says why (design 0081).
    if (c->toolProfiles.value(toolName, ToolProfile::Full) > session->profile) {
        reply(JsonRpc::result(
                id, ToolResult::error(notInProfile(toolName, session->profile)).toJson()));
        return;
    }

    if (requestsInFlight(*session) >= limits.maxConcurrentToolCalls) {
        reply(JsonRpc::result(id, ToolResult::error(tooManyInFlight()).toJson()));
        return;
    }

    // JSON-RPC ids are unique among the requests in flight: a second call with the same one
    // would take over the first one's place, and its cancelling.
    if (const auto running = session->activeCalls.value(requestKey(id)).lock();
        running && !running->finished) {
        reply(JsonRpc::error(id, JsonRpc::InvalidRequest,
                             QStringLiteral("A call with this id is still in progress")));
        return;
    }

    const QJsonValue rawArgs = params.value(QStringLiteral("arguments"));
    if (!rawArgs.isUndefined() && !rawArgs.isNull() && !rawArgs.isObject()) {
        reply(JsonRpc::error(id, JsonRpc::InvalidParams,
                             QStringLiteral("'arguments' must be an object")));
        return;
    }
    const QJsonObject args = rawArgs.toObject();

    // Input validation failures are reported as tool errors so the model can
    // correct itself.
    const QString validationError = validateArguments(it->inputSchema, args);
    if (!validationError.isEmpty()) {
        reply(JsonRpc::result(
                id,
                ToolResult::error(QStringLiteral("Invalid arguments: ") + validationError)
                        .toJson()));
        return;
    }

    const auto call = std::make_shared<ToolCallPrivate>();
    call->server = q;
    call->link = ioLink;
    call->guiLink = homeLink;
    call->session = session;
    call->sessionId = session->sessionless ? QString() : session->id; // decision 3 of 0073
    call->profile = session->profile;
    call->toolName = toolName;
    call->arguments = args;
    call->requestId = id;
    call->requestKey = requestKey(id);
    call->meta = params.value(QStringLiteral("_meta")).toObject();
    call->progressToken = call->meta.value(QStringLiteral("progressToken"));
    call->reply = reply;
    call->lateLog = lateCalls;
    call->quitting = quitting;
    session->activeCalls.insert(call->requestKey, call);
    if (const auto h = c->threadSafeHandlers.constFind(toolName);
        h != c->threadSafeHandlers.cend()) {
        // Runs right here, on the sessions' thread, whatever the server's thread is doing.
        {
            const std::scoped_lock lock(call->mutex);
            call->started = true;
            call->context = new QObject;
        }
        (*h)(ToolCall(call));
        return;
    }
    call->postedAtMs = nowMs();
    // The handler runs on the server's thread: inline in ServerThread mode, posted from the worker.
    homeLink->run([this, call] { startToolCall(call); });
    armStartTimeout(call);
}

void ServerPrivate::setLateToolWaitForTests(std::chrono::milliseconds wait)
{
    lateToolWait().store(static_cast<int>(wait.count()));
}

void ServerPrivate::waitForLateTool(const std::weak_ptr<Session> &session, const QJsonValue &id,
                                    const QJsonObject &params, const ReplyFunction &reply,
                                    qint64 deadlineMs) const
{
    const SessionPtr s = session.lock();
    if (!s)
        return; // the session ended meanwhile: no one to answer
    if (currentCatalog()->tools.contains(QString(kLateTool))) {
        handleToolsCall(s, id, params, reply);
        return;
    }
    if (nowMs() >= deadlineMs) {
        reply(JsonRpc::error(
                id, JsonRpc::InvalidParams,
                QStringLiteral("Unknown tool: %1. An application without Qt GUI has it once its "
                               "thread calls ThreadPort::setHandover(), and this one hasn't "
                               "within %2 s; with Qt GUI, it comes with the window tools.")
                        .arg(QString(kLateTool))
                        .arg(static_cast<double>(lateToolWaitMs()) / 1000.0)));
        return;
    }
    QTimer::singleShot(kLateToolPollMs, ioObject(), [this, session, id, params, reply, deadlineMs] {
        waitForLateTool(session, id, params, reply, deadlineMs);
    });
}

bool ServerPrivate::noteIsNew(const QString &sessionId, const QString &part,
                              const QString &chosen) const
{
    if (sessionId.isEmpty())
        return true; // a call with no session: nothing to remember it by
    if (matchNotesGiven.size() >= kMaxNotedSessions && !matchNotesGiven.contains(sessionId))
        matchNotesGiven.clear(); // a bound, not an expiry: a few notes are given again
    auto session = matchNotesGiven.find(sessionId);
    if (session == matchNotesGiven.end())
        session = matchNotesGiven.insert(sessionId, { });
    QHash<QString, QString> &given = session.value();
    const auto it = given.constFind(part);
    if (it != given.cend() && *it == chosen)
        return false;
    given.insert(part, chosen);
    return true;
}

bool ServerPrivate::waitForNames(qint64 postedAtMs, std::function<void()> then) const
{
    if (!QCoreApplication::instance())
        return false;
    (void)ObjectTree::roots(); // asks each new object of another thread for its name
    // Half of what is left of the start limit, which counts from when the call was posted:
    // a slow thread's name must not make the call time out as if the main thread had.
    std::chrono::milliseconds limit(2500);
    if (limits.guiResponseTimeout > std::chrono::milliseconds::zero()) {
        const qint64 left = limits.guiResponseTimeout.count() - (nowMs() - postedAtMs);
        limit = std::chrono::milliseconds(std::max<qint64>(left, 0) / 2);
    }
    return Detail::ObjectNames::get().waitForComing(limit, q, std::move(then));
}

void ServerPrivate::startToolCall(const std::shared_ptr<ToolCallPrivate> &call) const
{
    if (!call->namesAsked) {
        // Names of other threads' new objects first, so its specs match them (design 0119).
        call->namesAsked = true;
        if (waitForNames(call->postedAtMs, [this, call] { startToolCall(call); }))
            return;
    }
    const auto it = tools.constFind(call->toolName);
    if (it == tools.cend()) {
        // Removed after dispatch read the catalog.
        call->finish(ToolResult::error(QStringLiteral("Unknown tool: %1").arg(call->toolName)));
        return;
    }
    {
        const std::scoped_lock lock(call->mutex);
        if (call->finished || call->cancelled)
            return; // cancelled, or timed out (expire()), while it waited
        call->started = true;
        call->startedAtMs = nowMs();
        call->context = new QObject; // on the server's thread, where handlers use it
    }
    if (heldTools.contains(call->toolName)) {
        call->finish(ToolResult::error(heldWhy));
        return;
    }
    // The server's thread is running: a heartbeat, so that app_status, answered on the worker,
    // doesn't take a handler that kept the thread from its timer for a moment for a block.
    lastGuiTickMs = nowMs();
    const AsyncToolHandler handler = it->handler; // copy: the tool may be removed by the call
    // Specs the handler looks up that match several objects add a note to its result: once
    // a session, and again only when the spec then means another object (design 0100).
    const ObjectTree::MatchNotes notes([this, weak = std::weak_ptr(call)](const QString &note,
                                                                          const QString &part,
                                                                          const QString &chosen) {
        const auto c = weak.lock();
        if (!c)
            return;
        if (!noteIsNew(c->sessionId, part, chosen))
            return;
        const std::scoped_lock lock(c->mutex);
        if (!c->finished && !c->matchNotes.contains(note))
            c->matchNotes << note;
    });
    {
        // Noted while the handler runs: a stall meanwhile names it (design 0116).
        const Detail::MainThreadCalls::Scope noted(mainCalls, call->toolName);
        handler(ToolCall(call));
    }
    call->handlerReturned = true; // it may still finish later, asynchronously
}

/// @brief Sonde's own tools, in the order agents see them: as a typical session goes, from
///        looking at the application to acting, checking and diagnosing (design 0041).
///        A tool not on this list is an application's, and is listed before these.
static const QStringList &sondeToolOrder()
{
    static const QStringList order{
        // Look
        QStringLiteral("window_list"),
        QStringLiteral("window_screenshot"),
        QStringLiteral("object_tree"),
        QStringLiteral("object_inspect"),
        QStringLiteral("object_at"),
        // Act
        QStringLiteral("input_click"),
        QStringLiteral("input_text"),
        QStringLiteral("input_keys"),
        QStringLiteral("input_scroll"),
        QStringLiteral("input_drag"),
        QStringLiteral("input_move"),
        // Wait and check
        QStringLiteral("state_wait"),
        QStringLiteral("event_read"),
        QStringLiteral("event_wait"),
        QStringLiteral("mark_read"),
        // Data and commands
        QStringLiteral("model_read"),
        QStringLiteral("model_locate"),
        QStringLiteral("action_list"),
        QStringLiteral("object_invoke"),
        QStringLiteral("object_set"),
        // What changed
        QStringLiteral("state_snapshot"),
        QStringLiteral("state_diff"),
        QStringLiteral("state_record"),
        // Layout
        QStringLiteral("layout_explain"),
        QStringLiteral("layout_overflow"),
        // Signals
        QStringLiteral("signal_watch"),
        QStringLiteral("signal_unwatch"),
        QStringLiteral("signal_trace_start"),
        QStringLiteral("signal_trace_stop"),
        // The application
        QStringLiteral("app_info"),
        QStringLiteral("app_status"),
        QStringLiteral("app_stall_arm"),
        QStringLiteral("app_freeze"),
        QStringLiteral("app_handover"),
        QStringLiteral("window_resize"),
        // QML
        QStringLiteral("qml_eval"),
        QStringLiteral("qml_binding"),
        // Windows of the agent's own
        QStringLiteral("ui_template_list"),
        QStringLiteral("ui_open"),
        QStringLiteral("ui_close"),
        QStringLiteral("ui_template_save"),
        QStringLiteral("ui_template_delete"),
    };
    return order;
}

void ServerPrivate::insertTool(ToolEntry entry)
{
    const auto existing = tools.constFind(entry.definition.name);
    entry.added = existing != tools.cend() ? existing->added : ++toolsAdded;
    tools.insert(entry.definition.name, entry);
}

void ServerPrivate::publishCatalog()
{
    auto c = std::make_shared<Catalog>();
    c->name = name;
    c->version = version;
    for (const ToolProfile profile : kAllProfiles)
        c->instructions.at(profileSlot(profile)) = instructionsFor(profile);
    // An application's tools first, in the order added; then Sonde's, in their order.
    QList<const ToolEntry *> listed;
    for (const auto &t : std::as_const(tools))
        listed.append(&t);
    const QStringList &order = sondeToolOrder();
    const auto rank = [&order](const ToolEntry *t) {
        return std::pair{ order.indexOf(t->definition.name), t->added };
    };
    std::sort(listed.begin(), listed.end(),
              [&rank](const ToolEntry *a, const ToolEntry *b) { return rank(a) < rank(b); });
    for (const ToolEntry *t : std::as_const(listed)) {
        const QJsonObject entry = t->definition.toJson();
        for (std::size_t p = profileSlot(profileOf(t->definition)); p < c->toolsList.size(); ++p)
            c->toolsList.at(p).append(entry);
    }
    for (const auto &t : std::as_const(tools)) {
        c->tools.insert(t.definition.name, t.definition);
        c->toolProfiles.insert(t.definition.name, profileOf(t.definition));
        if (t.threadSafe)
            c->threadSafeHandlers.insert(t.definition.name, t.handler);
    }
    for (const auto &r : std::as_const(resources)) {
        c->resourcesList.append(r.definition.toJson());
        if (r.threadSafe)
            c->threadSafeResources.insert(r.definition.uri, { r.definition, r.reader });
    }
    for (const auto &t : resourceTemplates)
        c->resourceTemplatesList.append(t.definition.toJson());
    for (auto it = ownMethods.cbegin(); it != ownMethods.cend(); ++it)
        c->methods.insert(it.key());
    for (const auto &source : std::as_const(sources)) {
        if (source && !c->eventTypes.contains(source->name())) {
            c->eventsList.append(eventTypeJson(*source));
            c->eventTypes.insert(source->name());
        }
    }
    const std::scoped_lock lock(catalogMutex);
    catalog = std::move(c);
}

std::shared_ptr<const Catalog> ServerPrivate::currentCatalog() const
{
    const std::scoped_lock lock(catalogMutex);
    return catalog;
}

QJsonObject ServerPrivate::handleResourcesRead(const QJsonValue &id,
                                               const QJsonObject &params) const
{
    const QString uri = params.value(QStringLiteral("uri")).toString();
    // Each reader is copied out before it runs, with what is read after it: a reader may
    // add or remove resources and templates (directly, or from a nested event loop), which
    // would destroy the entry, and the function running, under it.
    if (const auto it = resources.constFind(uri); it != resources.cend()) {
        const ResourceDefinition definition = it->definition;
        const auto reader = it->reader;
        return resourceResponse(id, definition, reader(uri));
    }
    // Then the templates, in the order they were added: the first that matches answers,
    // and its "no such resource" is final (design 0111, D3).
    for (const auto &t : resourceTemplates) {
        const std::optional<QHash<QString, QString>> values = t.pattern.match(uri);
        if (!values)
            continue;
        const QString mimeType = t.definition.mimeType;
        const auto reader = t.reader;
        const Expected<ResourceContents> contents = reader(uri, *values);
        if (!contents) {
            const QString why = contents.error().message;
            return JsonRpc::error(id, -32002,
                                  why.isEmpty() ? QStringLiteral("Resource not found")
                                                : QStringLiteral("Resource not found: ") + why,
                                  QJsonObject{ { QStringLiteral("uri"), uri } });
        }
        ResourceDefinition read;
        read.uri = uri;
        read.mimeType = mimeType;
        return resourceResponse(id, read, *contents);
    }
    return JsonRpc::error(id, -32002, QStringLiteral("Resource not found"),
                          QJsonObject{ { QStringLiteral("uri"), uri } });
}

QJsonObject ServerPrivate::resourceResponse(const QJsonValue &id,
                                            const ResourceDefinition &definition,
                                            const ResourceContents &c)
{
    QJsonObject content{ { QStringLiteral("uri"), definition.uri } };
    const QString mime = c.mimeType.isEmpty() ? definition.mimeType : c.mimeType;
    if (!mime.isEmpty())
        content.insert(QStringLiteral("mimeType"), mime);
    if (c.isBinary) {
        content.insert(QStringLiteral("blob"), QString::fromLatin1(c.blob.toBase64()));
    } else {
        content.insert(QStringLiteral("text"), c.text);
    }
    return JsonRpc::result(id,
                           QJsonObject{ { QStringLiteral("contents"), QJsonArray{ content } } });
}

void ServerPrivate::holdTools(const QSet<QString> &names, const QString &why)
{
    heldTools = names;
    heldWhy = why;
}

} // namespace Sonde
