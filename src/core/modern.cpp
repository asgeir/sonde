/// @file modern.cpp
/// @brief MCP 2026-07-28, which has no handshake (design 0073): requests that carry their
///        version, server/discover, the fields every result gets, subscriptions/listen.

#include "server_p.h"

#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>

namespace Sonde {

namespace {

/// @brief The one 2026-07-28 version Sonde speaks.
const QString &modernVersion()
{
    return ServerPrivate::modernProtocolVersion();
}

/// @brief The _meta keys of a 2026-07-28 request and result.
namespace Meta {
/// @brief The request's protocol version.
constexpr QLatin1StringView protocolVersion("io.modelcontextprotocol/protocolVersion");
/// @brief The client's capabilities.
constexpr QLatin1StringView clientCapabilities("io.modelcontextprotocol/clientCapabilities");
/// @brief The client's name and version.
constexpr QLatin1StringView clientInfo("io.modelcontextprotocol/clientInfo");
/// @brief The server's name and version, in a result.
constexpr QLatin1StringView serverInfo("io.modelcontextprotocol/serverInfo");
/// @brief The subscriptions/listen request a notification belongs to.
constexpr QLatin1StringView subscriptionId("io.modelcontextprotocol/subscriptionId");
} // namespace Meta

/// @brief Whether results of @p method carry the caching hints (SEP-2549).
bool isCacheable(const QString &method)
{
    return method == QLatin1StringView("server/discover")
            || method == QLatin1StringView("tools/list")
            || method == QLatin1StringView("resources/list")
            || method == QLatin1StringView("resources/templates/list")
            || method == QLatin1StringView("resources/read");
}

/// @brief Methods 2026-07-28 removed, or replaced by subscriptions/listen: "not found" for a
///        modern request, as an unknown method is.
bool isRemoved(const QString &method)
{
    return method == QLatin1StringView("ping") || method == QLatin1StringView("logging/setLevel")
            || method == QLatin1StringView("resources/subscribe")
            || method == QLatin1StringView("resources/unsubscribe");
}

/// @brief Puts a 2026-07-28 response into its shape: every result gets resultType and the
///        server's info in _meta, the cacheable ones the caching hints; Sonde's legacy error
///        codes become the 2026-07-28 ones (design 0073, decision 7).
struct ModernReply
{
    QString method; ///< The request's method.
    QJsonObject serverInfo; ///< io.modelcontextprotocol/serverInfo.
    ReplyFunction reply; ///< Where the answer goes.

    /// @brief Reshapes @p response and passes it on. An empty one (cancelled) passes as is.
    void operator()(const QJsonObject &response) const
    {
        if (response.isEmpty()) {
            reply(response);
            return;
        }
        QJsonObject out = response;
        if (response.contains(QStringLiteral("result"))) {
            QJsonObject result = response.value(QStringLiteral("result")).toObject();
            result.insert(QStringLiteral("resultType"), QStringLiteral("complete"));
            QJsonObject meta = result.value(QStringLiteral("_meta")).toObject();
            meta.insert(Meta::serverInfo, serverInfo);
            result.insert(QStringLiteral("_meta"), meta);
            if (isCacheable(method)) {
                // Sonde's lists change while it runs, and its resources are live state
                // (decision 6); list_changed says when to fetch again.
                result.insert(QStringLiteral("ttlMs"), 0);
                result.insert(QStringLiteral("cacheScope"), QStringLiteral("private"));
            }
            out.insert(QStringLiteral("result"), result);
        } else if (QJsonObject error = response.value(QStringLiteral("error")).toObject();
                   error.value(QStringLiteral("code")).toInt() == JsonRpc::NotAdmitted) {
            // -32002 must not be sent: a missing resource is invalid params, a client not
            // let in is Sonde's own code.
            error.insert(QStringLiteral("code"),
                         method == QLatin1StringView("resources/read") ? JsonRpc::InvalidParams
                                                                       : JsonRpc::Refused);
            out.insert(QStringLiteral("error"), error);
        }
        reply(out);
    }
};

} // namespace

const QString &ServerPrivate::modernProtocolVersion()
{
    static const QString v = QStringLiteral("2026-07-28");
    return v;
}

QJsonObject ServerPrivate::modernMetaError(const QJsonValue &id, const QJsonObject &params)
{
    const QJsonObject meta = params.value(QStringLiteral("_meta")).toObject();
    const QJsonValue requested = meta.value(Meta::protocolVersion);
    if (!requested.isString()) {
        return JsonRpc::error(id, JsonRpc::InvalidParams,
                              QStringLiteral("Missing _meta.%1").arg(Meta::protocolVersion));
    }
    if (requested.toString() != modernVersion()) {
        // Only 2026-07-28: a legacy version listed here would invite requests without the
        // handshake that the legacy era needs (0073, open questions).
        return JsonRpc::error(
                id, JsonRpc::UnsupportedProtocolVersion,
                QStringLiteral("Unsupported protocol version"),
                QJsonObject{ { QStringLiteral("supported"), QJsonArray{ modernVersion() } },
                             { QStringLiteral("requested"), requested } });
    }
    if (!meta.value(Meta::clientCapabilities).isObject()) {
        return JsonRpc::error(id, JsonRpc::InvalidParams,
                              QStringLiteral("Missing _meta.%1").arg(Meta::clientCapabilities));
    }
    return { };
}

bool Session::isModern() const
{
    return protocolVersion == modernVersion();
}

bool ServerPrivate::isModernRequest(const QString &method, const QJsonObject &params)
{
    if (method == QLatin1StringView("server/discover"))
        return true; // only 2026-07-28 has it
    if (method == QLatin1StringView("initialize"))
        return false; // selects the legacy era, whatever its _meta says
    return params.value(QStringLiteral("_meta")).toObject().contains(Meta::protocolVersion);
}

void ServerPrivate::handleModernRequest(const SessionPtr &session, const QString &method,
                                        const QJsonValue &id, const QJsonObject &params,
                                        const ReplyFunction &reply)
{
    const auto c = currentCatalog();
    const ReplyFunction modern =
            ModernReply{ method,
                         QJsonObject{ { QStringLiteral("name"), c->name },
                                      { QStringLiteral("version"), c->version } },
                         reply };
    const QJsonObject meta = params.value(QStringLiteral("_meta")).toObject();
    if (const QJsonObject error = modernMetaError(id, params); !error.isEmpty()) {
        modern(error);
        return;
    }
    if (session->transport == QLatin1StringView("http") && !session->sessionless) {
        // The transport serves a 2026-07-28 POST without a session; one can reach a legacy
        // session only inside a batch, where its answer couldn't be streamed (design 0073).
        modern(JsonRpc::error(id, JsonRpc::InvalidRequest,
                              QStringLiteral("MCP %1 requests can't be part of a batch; send "
                                             "each in a POST of its own")
                                      .arg(modernVersion())));
        return;
    }
    if (session->protocolVersion.isEmpty())
        session->protocolVersion = modernVersion(); // its first request chose the era
    if (session->clientInfo.isEmpty() && meta.value(Meta::clientInfo).isObject())
        session->clientInfo = meta.value(Meta::clientInfo).toObject(); // for sessions(), approval

    // Answered at once, approved or not: it reveals the name, version and instructions, and
    // nothing of the application's state (decision 2).
    if (method == QLatin1StringView("server/discover")) {
        modern(JsonRpc::result(id, discoverResult(*session)));
        return;
    }
    if (isRemoved(method)) {
        modern(JsonRpc::error(id, JsonRpc::MethodNotFound,
                              QStringLiteral("Method not found: %1 (not in MCP %2)")
                                      .arg(method, modernVersion())));
        return;
    }

    switch (session->admission) {
    case Session::Admission::Admitted:
        routeModern(session, method, id, params, modern);
        return;
    case Session::Admission::Waiting:
        session->waiting.append({ method, id, params, modern });
        return;
    case Session::Admission::New:
        break;
    }
    if (!hasApproval) {
        admit(*session);
        routeModern(session, method, id, params, modern);
        return;
    }
    // No handshake to wait on: the request waits for the application's answer instead of
    // getting an error, and so do those that follow it (decision 2).
    session->waiting.append({ method, id, params, modern });
    askApproval(session, [this](const SessionPtr &s, bool approved, const QString &reason) {
        if (approved)
            admit(*s);
        settleWaiting(s, approved ? QString() : reason);
        if (!approved)
            closeSession(s->id);
    });
}

void ServerPrivate::settleWaiting(const SessionPtr &session, const QString &refusal)
{
    const auto waiting = std::exchange(session->waiting, { });
    for (const auto &w : waiting) {
        if (!refusal.isEmpty()) {
            w.reply(JsonRpc::error(w.id, JsonRpc::Refused, refusal));
        } else if (sessions.contains(session->id)) {
            routeModern(session, w.method, w.id, w.params, w.reply);
        }
    }
}

void ServerPrivate::routeModern(const SessionPtr &session, const QString &method,
                                const QJsonValue &id, const QJsonObject &params,
                                const ReplyFunction &reply)
{
    if (method == QLatin1StringView("subscriptions/listen")) {
        handleListen(session, id, params, reply);
        return;
    }
    if (handleEventsRequest(session, method, id, params, reply))
        return;
    route(session, method, id, params, reply);
}

QJsonObject ServerPrivate::discoverResult(const Session &session) const
{
    const auto c = currentCatalog();
    // No logging: 2026-07-28 deprecates it, and Sonde sends no log notifications to these
    // clients (decision 4).
    QJsonObject result{
        { QStringLiteral("supportedVersions"), QJsonArray{ modernVersion() } },
        { QStringLiteral("capabilities"),
          QJsonObject{
                  { QStringLiteral("tools"),
                    QJsonObject{ { QStringLiteral("listChanged"), true } } },
                  { QStringLiteral("resources"),
                    QJsonObject{ { QStringLiteral("subscribe"), true },
                                 { QStringLiteral("listChanged"), true } } },
                  // Sources come and go while the application runs (design 0075).
                  { QStringLiteral("extensions"),
                    QJsonObject{ { QStringLiteral("io.modelcontextprotocol/events"),
                                   QJsonObject{ { QStringLiteral("listChanged"), true } } } } },
          } },
    };
    putInstructions(result, session.profile);
    return result;
}

void ServerPrivate::handleListen(const SessionPtr &session, const QJsonValue &id,
                                 const QJsonObject &params, const ReplyFunction &reply)
{
    const QString key = requestKey(id);
    if (session->listens.contains(key)) {
        reply(JsonRpc::error(id, JsonRpc::InvalidRequest,
                             QStringLiteral("A subscriptions/listen with this id is open")));
        return;
    }
    // Bounded as event streams are, and counted apart from them (design 0074): each is held
    // open, and every change is sent to each.
    if (listensOpen(*session) >= limits.maxConcurrentToolCalls) {
        reply(JsonRpc::error(
                id, JsonRpc::ResourceExhausted,
                QStringLiteral("Too many open subscriptions/listen requests (%1); "
                               "end one first")
                        .arg(limits.maxConcurrentToolCalls),
                QJsonObject{ { QStringLiteral("limit"), QStringLiteral("subscriptions") },
                             { QStringLiteral("max"), limits.maxConcurrentToolCalls } }));
        return;
    }
    const QJsonObject asked = params.value(QStringLiteral("notifications")).toObject();
    Session::Listen listen;
    listen.id = id;
    listen.reply = reply;
    listen.listChangesSeen = listChanges; // what changed before, its client lists afresh
    // What Sonde agrees to; prompts it has none of, so it doesn't.
    QJsonObject agreed;
    if (asked.value(QStringLiteral("toolsListChanged")).toBool()) {
        listen.toolsListChanged = true;
        agreed.insert(QStringLiteral("toolsListChanged"), true);
    }
    if (asked.value(QStringLiteral("resourcesListChanged")).toBool()) {
        listen.resourcesListChanged = true;
        agreed.insert(QStringLiteral("resourcesListChanged"), true);
    }
    if (asked.value(QStringLiteral("eventsListChanged")).toBool()) {
        listen.eventsListChanged = true; // the Events extension (design 0075)
        agreed.insert(QStringLiteral("eventsListChanged"), true);
    }
    QJsonArray uris;
    for (const auto &uri : asked.value(QStringLiteral("resourceSubscriptions")).toArray()) {
        if (uri.isString() && !listen.resourceSubscriptions.contains(uri.toString())) {
            listen.resourceSubscriptions.insert(uri.toString());
            uris.append(uri);
        }
    }
    if (!uris.isEmpty())
        agreed.insert(QStringLiteral("resourceSubscriptions"), uris);
    session->listens.insert(key, listen);
    notify(*session, QStringLiteral("notifications/subscriptions/acknowledged"),
           QJsonObject{ { QStringLiteral("_meta"), QJsonObject{ { Meta::subscriptionId, id } } },
                        { QStringLiteral("notifications"), agreed } });
}

void ServerPrivate::endListens(Session &session)
{
    // The server ends them: a completion result (subscriptions page, SHOULD), and
    // notifications/cancelled (cancellation page, MUST), the result first.
    const auto listens = std::exchange(session.listens, { });
    for (const auto &l : listens) {
        l.reply(JsonRpc::result(l.id,
                                QJsonObject{ { QStringLiteral("_meta"),
                                               QJsonObject{ { Meta::subscriptionId, l.id } } } }));
        notify(session, QStringLiteral("notifications/cancelled"),
               QJsonObject{ { QStringLiteral("requestId"), l.id } });
    }
}

void ServerPrivate::notifyListChanged(const QString &method, quint64 change)
{
    const bool toolList = method == QLatin1StringView("notifications/tools/list_changed");
    const bool eventList = method == QLatin1StringView("notifications/events/list_changed");
    const auto all = sessions;
    for (const SessionPtr &s : all) {
        if (s->admission != Session::Admission::Admitted)
            continue;
        if (!s->isModern()) {
            // The Events extension is for 2026-07-28 only (0075, decision 5).
            if (!eventList && s->listChangesSeen < change)
                notify(*s, method, { });
            continue;
        }
        // A copy: writing may end the session, and its listens with it.
        const auto listens = s->listens;
        for (const auto &l : listens) {
            bool asked = l.resourcesListChanged;
            if (toolList) {
                asked = l.toolsListChanged;
            } else if (eventList) {
                asked = l.eventsListChanged;
            }
            if (asked && l.listChangesSeen < change) {
                notify(*s, method,
                       QJsonObject{ { QStringLiteral("_meta"),
                                      QJsonObject{ { Meta::subscriptionId, l.id } } } });
            }
        }
    }
}

void ServerPrivate::notifyResourceUpdated(const QString &uri)
{
    // Sessions belong to their own thread: posted there (inline in ServerThread mode).
    ioLink->run([d = this, uri] {
        const auto all = d->sessions;
        for (const SessionPtr &s : all) {
            if (s->subscriptions.contains(uri)) {
                d->notify(*s, QStringLiteral("notifications/resources/updated"),
                          QJsonObject{ { QStringLiteral("uri"), uri } });
            }
            // A copy: writing may end the session, and its listens with it.
            const auto listens = s->listens;
            for (const auto &l : listens) {
                if (l.resourceSubscriptions.contains(uri)) {
                    d->notify(*s, QStringLiteral("notifications/resources/updated"),
                              QJsonObject{ { QStringLiteral("uri"), uri },
                                           { QStringLiteral("_meta"),
                                             QJsonObject{ { Meta::subscriptionId, l.id } } } });
                }
            }
        }
    });
}

} // namespace Sonde
