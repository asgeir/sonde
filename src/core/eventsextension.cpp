/// @file eventsextension.cpp
/// @brief MCP's Events extension (design 0075): each event source as an event type, read
///        with events/poll or pushed on an events/stream, from a cursor.

#include "eventsource_p.h"
#include "server_p.h"

#include <sonde/schema.h>

#include <QtCore/QJsonArray>

namespace Sonde {

namespace {

/// @brief The _meta key that tags a notification with its events/stream request.
constexpr QLatin1StringView kSubscriptionIdKey("io.modelcontextprotocol/subscriptionId");
/// @brief events/poll's maxEvents when the client gives none.
constexpr int kDefaultMaxEvents = 100;
/// @brief The most events one events/poll returns.
constexpr int kMaxEvents = 1000;
/// @brief The events one scan reads for a stream before sending them.
constexpr int kStreamBatch = 1000;
/// @brief nextPollMs after a poll that found events.
constexpr int kNextPollBusyMs = 1000;
/// @brief nextPollMs after a poll that found none.
constexpr int kNextPollQuietMs = 5000;
/// @brief The heartbeat when the client asks for none (the extension's recommendation).
constexpr int kDefaultHeartbeatMs = 30000;
/// @brief The shortest heartbeat granted (decision 4).
constexpr int kMinHeartbeatMs = 5000;
/// @brief The longest heartbeat granted: under common proxies' idle timeouts.
constexpr int kMaxHeartbeatMs = 60000;

/// @brief The filter arguments an event type takes: event_read's that apply within one
///        source.
const QStringList &argumentNames()
{
    static const QStringList names{ QStringLiteral("minLevel"), QStringLiteral("category"),
                                    QStringLiteral("contains"), QStringLiteral("regex") };
    return names;
}

/// @brief Where a subscription starts, from events/poll's or events/stream's parameters.
struct Start
{
    QString name; ///< The event type.
    EventFilter filter; ///< Its arguments, with `since` where delivery starts.
    bool truncated = false; ///< Events before the start are lost (another instance).
    QDateTime notBefore; ///< From maxAgeMs: older events are skipped.
};

/// @brief @p params' `_meta` with the subscription id @p id.
QJsonObject subscriptionMeta(const QJsonValue &id)
{
    return QJsonObject{ { kSubscriptionIdKey, id } };
}

} // namespace

QJsonObject ServerPrivate::eventTypeJson(const EventSource &source)
{
    const QJsonObject inputSchema{
        { QStringLiteral("type"), QStringLiteral("object") },
        { QStringLiteral("properties"),
          QJsonObject{
                  { QStringLiteral("minLevel"),
                    Schema::enumProperty(logLevelNames(), QStringLiteral("Lowest level.")) },
                  { QStringLiteral("category"),
                    Schema::property(JsonType::String, QStringLiteral("Only this category.")) },
                  { QStringLiteral("contains"),
                    Schema::property(JsonType::String,
                                     QStringLiteral("Text in the message or category.")) },
                  { QStringLiteral("regex"),
                    Schema::property(
                            JsonType::String,
                            QStringLiteral("Regular expression on the message or category.")) },
          } },
        { QStringLiteral("additionalProperties"), false },
    };
    // Event::toJson()'s fields, but the source (the type's name) and the timestamp (the
    // extension's own field).
    const QJsonObject payloadSchema{
        { QStringLiteral("type"), QStringLiteral("object") },
        { QStringLiteral("properties"),
          QJsonObject{
                  { QStringLiteral("sequence"),
                    Schema::property(JsonType::Integer,
                                     QStringLiteral("Its number in the application's event "
                                                    "buffer, as event_read shows it.")) },
                  { QStringLiteral("level"),
                    Schema::enumProperty(logLevelNames(), QStringLiteral("Severity.")) },
                  { QStringLiteral("category"),
                    Schema::property(JsonType::String, QStringLiteral("Sub-category, if any.")) },
                  { QStringLiteral("message"),
                    Schema::property(JsonType::String, QStringLiteral("What happened.")) },
                  { QStringLiteral("data"), Detail::eventDataSchema(&source) },
          } },
        { QStringLiteral("required"),
          QJsonArray{ QStringLiteral("sequence"), QStringLiteral("level"),
                      QStringLiteral("message"), QStringLiteral("data") } },
    };
    return QJsonObject{
        { QStringLiteral("name"), source.name() },
        { QStringLiteral("description"),
          source.description().isEmpty() ? QStringLiteral("Events from '%1'").arg(source.name())
                                         : source.description() },
        { QStringLiteral("delivery"),
          QJsonArray{ QStringLiteral("poll"), QStringLiteral("push") } },
        { QStringLiteral("inputSchema"), inputSchema },
        { QStringLiteral("payloadSchema"), payloadSchema },
    };
}

QJsonObject ServerPrivate::eventsListResult() const
{
    // One page: a list as long as the application's sources.
    return QJsonObject{ { QStringLiteral("events"), currentCatalog()->eventsList } };
}

namespace {

/// @brief The event @p e as the extension's event occurrence: its id is the cursor that
///        points at it, its data Sonde's event without the source and time.
QJsonObject occurrence(const QString &instance, const Event &e)
{
    QJsonObject payload{
        { QStringLiteral("sequence"), static_cast<qint64>(e.sequence) },
        { QStringLiteral("level"), logLevelName(e.level) },
        { QStringLiteral("message"), e.message },
        { QStringLiteral("data"), e.data },
    };
    if (!e.category.isEmpty())
        payload.insert(QStringLiteral("category"), e.category);
    return QJsonObject{
        { QStringLiteral("eventId"), instance + QLatin1Char(':') + QString::number(e.sequence) },
        { QStringLiteral("name"), e.source },
        { QStringLiteral("timestamp"), e.timestamp.toUTC().toString(Qt::ISODateWithMs) },
        { QStringLiteral("data"), payload },
    };
}

/// @brief The cursor pointing after event @p sequence of @p instance.
QString cursorFor(const QString &instance, quint64 sequence)
{
    return instance + QLatin1Char(':') + QString::number(sequence);
}

/// @brief Reads where a subscription starts from @p params (events/poll's or events/stream's).
///        @return The start, or an error response for @p id in @p error.
std::optional<Start> parseStart(const QJsonValue &id, const QJsonObject &params,
                                const Catalog &catalog, const QString &instance,
                                quint64 lastSequence, QJsonObject *error)
{
    const auto invalid = [&](const QString &message) {
        *error = JsonRpc::error(id, JsonRpc::InvalidParams, message);
        return std::nullopt;
    };
    Start start;
    const QJsonValue name = params.value(QStringLiteral("name"));
    if (!name.isString())
        return invalid(QStringLiteral("Missing the event type's name"));
    start.name = name.toString();
    if (!catalog.eventTypes.contains(start.name)) {
        *error = JsonRpc::error(
                id, JsonRpc::NotFound,
                QStringLiteral("No event type '%1'; events/list lists them").arg(start.name),
                QJsonObject{ { QStringLiteral("kind"), QStringLiteral("event") } });
        return std::nullopt;
    }

    const QJsonValue arguments = params.value(QStringLiteral("arguments"));
    if (!arguments.isUndefined() && !arguments.isNull() && !arguments.isObject())
        return invalid(QStringLiteral("arguments must be an object"));
    const QJsonObject args = arguments.toObject();
    for (auto it = args.begin(); it != args.end(); ++it) {
        if (!argumentNames().contains(it.key())) {
            return invalid(QStringLiteral("Unknown argument '%1'; use: %2")
                                   .arg(it.key(), argumentNames().join(QStringLiteral(", "))));
        }
        if (!it.value().isString())
            return invalid(QStringLiteral("The argument '%1' must be a string").arg(it.key()));
    }
    QString filterError;
    // fromArguments() reads minLevel, contains and regex; sources and sinceSequence can't be
    // among them, since only the names above are let through.
    const auto filter = EventFilter::fromArguments(args, &filterError);
    if (!filter)
        return invalid(filterError);
    start.filter = *filter;
    start.filter.sources = QStringList{ start.name };
    start.filter.category = args.value(QStringLiteral("category")).toString();

    const QJsonValue maxAge = params.value(QStringLiteral("maxAgeMs"));
    if (!maxAge.isUndefined() && !maxAge.isNull()) {
        if (!maxAge.isDouble() || maxAge.toDouble() < 0)
            return invalid(QStringLiteral("maxAgeMs must be a number of milliseconds"));
        start.notBefore = QDateTime::currentDateTime().addMSecs(
                -static_cast<qint64>(qMin(maxAge.toDouble(), 1e15)));
    }

    // The table in design 0075, "Cursors and event ids".
    const QJsonValue cursor = params.value(QStringLiteral("cursor"));
    if (cursor.isUndefined() || cursor.isNull()) {
        start.filter.since = lastSequence; // from now
        return start;
    }
    const QString text = cursor.toString();
    const qsizetype colon = text.lastIndexOf(QLatin1Char(':'));
    bool ok = false;
    const quint64 sequence = colon > 0 ? text.mid(colon + 1).toULongLong(&ok) : 0;
    if (!cursor.isString() || !ok) {
        return invalid(QStringLiteral("Not a cursor this server gave: %1")
                               .arg(cursor.isString() ? text : QStringLiteral("not a string")));
    }
    if (text.left(colon) != instance) {
        // An earlier run of the application: what the new one buffered, all of it.
        start.filter.since = 0;
        start.truncated = true;
        return start;
    }
    start.filter.since = sequence; // scan() takes one later than any as "from now"
    return start;
}

} // namespace

bool ServerPrivate::handleEventsRequest(const SessionPtr &session, const QString &method,
                                        const QJsonValue &id, const QJsonObject &params,
                                        const ReplyFunction &reply)
{
    if (method == QLatin1StringView("events/list")) {
        reply(JsonRpc::result(id, eventsListResult()));
        return true;
    }
    if (method == QLatin1StringView("events/poll")) {
        // Answered here, from the buffer, as event_read is: it needs no other thread.
        reply(eventsPoll(id, params));
        return true;
    }
    if (method == QLatin1StringView("events/stream")) {
        openEventStream(session, id, params, reply);
        return true;
    }
    return false;
}

QJsonObject ServerPrivate::eventsPoll(const QJsonValue &id, const QJsonObject &params) const
{
    QJsonObject error;
    const auto start = parseStart(id, params, *currentCatalog(), eventsInstance,
                                  eventBuffer->lastSequence(), &error);
    if (!start)
        return error;
    int maxEvents = kDefaultMaxEvents;
    if (const QJsonValue max = params.value(QStringLiteral("maxEvents")); max.isDouble())
        maxEvents = static_cast<int>(qBound(1.0, max.toDouble(), static_cast<double>(kMaxEvents)));
    const EventBuffer::Scan scan = eventBuffer->scan(start->filter, maxEvents, start->notBefore);
    QJsonArray events;
    for (const Event &e : scan.events)
        events.append(occurrence(eventsInstance, e));
    return JsonRpc::result(
            id,
            QJsonObject{
                    { QStringLiteral("events"), events },
                    { QStringLiteral("cursor"), cursorFor(eventsInstance, scan.cursor) },
                    { QStringLiteral("truncated"), start->truncated || scan.lost || scan.aged },
                    { QStringLiteral("hasMore"), scan.hasMore },
                    { QStringLiteral("nextPollMs"),
                      scan.events.isEmpty() ? kNextPollQuietMs : kNextPollBusyMs },
            });
}

void ServerPrivate::openEventStream(const SessionPtr &session, const QJsonValue &id,
                                    const QJsonObject &params, const ReplyFunction &reply)
{
    const QString key = requestKey(id);
    if (session->streams.contains(key)) {
        reply(JsonRpc::error(id, JsonRpc::InvalidRequest,
                             QStringLiteral("An events/stream with this id is open")));
        return;
    }
    // Counted apart from the calls, which the extension requires (decision 4).
    if (eventStreamsOpen(*session) >= limits.maxConcurrentToolCalls) {
        reply(JsonRpc::error(
                id, JsonRpc::ResourceExhausted,
                session->sessionless
                        ? QStringLiteral("Too many open event streams over HTTP (%1); close one")
                        : QStringLiteral("Too many open event streams on this connection (%1); "
                                         "end one with notifications/cancelled")
                                  .arg(limits.maxConcurrentToolCalls),
                QJsonObject{ { QStringLiteral("limit"), QStringLiteral("subscriptions") },
                             { QStringLiteral("max"), limits.maxConcurrentToolCalls } }));
        return;
    }
    QJsonObject error;
    const auto start = parseStart(id, params, *currentCatalog(), eventsInstance,
                                  eventBuffer->lastSequence(), &error);
    if (!start) {
        reply(error);
        return;
    }
    int heartbeatMs = kDefaultHeartbeatMs;
    if (const QJsonValue asked = params.value(QStringLiteral("heartbeatMs")); asked.isDouble()) {
        heartbeatMs =
                static_cast<int>(qBound(static_cast<double>(kMinHeartbeatMs), asked.toDouble(),
                                        static_cast<double>(kMaxHeartbeatMs)));
    }

    Session::EventStream stream;
    stream.id = id;
    stream.name = start->name;
    stream.filter = start->filter;
    stream.heartbeatMs = heartbeatMs;
    stream.reply = reply;
    // Stopped first: the timer may be deleted later than the stream ends.
    stream.heartbeat = std::shared_ptr<QTimer>(new QTimer, [](QTimer *t) {
        t->stop();
        t->deleteLater();
    });
    stream.heartbeat->setInterval(heartbeatMs);
    const std::weak_ptr<Session> weak = session;
    QObject::connect(stream.heartbeat.get(), &QTimer::timeout, stream.heartbeat.get(),
                     [this, weak, key] {
                         const SessionPtr s = weak.lock();
                         if (!s)
                             return;
                         const auto it = s->streams.find(key);
                         if (it == s->streams.end())
                             return;
                         // notifyStream() reads the stream only before it writes.
                         notifyStream(*s, *it, QStringLiteral("notifications/events/heartbeat"),
                                      QJsonObject{ { QStringLiteral("cursor"),
                                                     cursorFor(eventsInstance, it->cursor) } });
                     });

    // What the buffer has from the cursor, before anything is sent: `active` says whether
    // some of it is gone. The stream starts before it, and catches up on the backlog as on
    // any new event.
    const EventBuffer::Scan backlog = eventBuffer->scan(start->filter, 0, start->notBefore);
    stream.cursor = backlog.cursor;
    session->streams.insert(key, stream);
    if (!notifyStream(*session, stream, QStringLiteral("notifications/events/active"),
                      QJsonObject{ { QStringLiteral("cursor"),
                                     cursorFor(eventsInstance, backlog.cursor) },
                                   { QStringLiteral("truncated"),
                                     start->truncated || backlog.lost || backlog.aged },
                                   { QStringLiteral("heartbeatMs"), heartbeatMs } })) {
        // Above the write mark: it begins once the client reads (design 0074).
        if (const auto it = session->streams.find(key); it != session->streams.end())
            it->gap = true;
    }
    stream.heartbeat->start();
    deliverEventStream(session, key);
}

bool ServerPrivate::notifyStream(Session &session, const Session::EventStream &stream,
                                 const QString &method, QJsonObject params)
{
    // Held here: writing may end the session, and the stream with it (a failed write can
    // close a local socket at once).
    const std::shared_ptr<QTimer> heartbeat = stream.heartbeat;
    params.insert(QStringLiteral("_meta"), subscriptionMeta(stream.id));
    const bool written = session.notify && session.notify(JsonRpc::notification(method, params));
    if (written && heartbeat)
        heartbeat->start(); // quiet for heartbeatMs from now
    return written;
}

void ServerPrivate::deliverEventStreams()
{
    const auto all = sessions;
    for (const SessionPtr &s : all) {
        const QStringList keys = s->streams.keys();
        for (const QString &key : keys)
            deliverEventStream(s, key);
    }
}

void ServerPrivate::deliverEventStream(const SessionPtr &session, const QString &key)
{
    // From the buffer, from the stream's cursor: an event the client couldn't take above the
    // write mark is sent once it drains, and only those the buffer dropped meanwhile are
    // lost, which `active` says. Looked up again after each message: writing may end it.
    for (;;) {
        auto it = session->streams.find(key);
        if (it == session->streams.end() || it->gap)
            return;
        const Session::EventStream stream = *it;
        EventFilter filter = stream.filter;
        filter.since = stream.cursor;
        const EventBuffer::Scan scan = eventBuffer->scan(filter, kStreamBatch, QDateTime());
        quint64 sent = stream.cursor; // the newest the client has been given, or passed over
        bool blocked = false;
        if (scan.lost) {
            const quint64 from =
                    scan.events.isEmpty() ? scan.cursor : scan.events.constFirst().sequence - 1;
            blocked = !notifyStream(
                    *session, stream, QStringLiteral("notifications/events/active"),
                    QJsonObject{ { QStringLiteral("cursor"), cursorFor(eventsInstance, from) },
                                 { QStringLiteral("truncated"), true },
                                 { QStringLiteral("heartbeatMs"), stream.heartbeatMs } });
            if (!blocked)
                sent = from;
        }
        for (qsizetype i = 0; !blocked && i < scan.events.size(); ++i) {
            const Event &e = scan.events.at(i);
            QJsonObject event = occurrence(eventsInstance, e);
            event.insert(QStringLiteral("cursor"), cursorFor(eventsInstance, e.sequence));
            blocked = !notifyStream(*session, stream, QStringLiteral("notifications/events/event"),
                                    event);
            if (!blocked)
                sent = e.sequence;
        }
        it = session->streams.find(key);
        if (it == session->streams.end())
            return; // ended while it was written to
        if (blocked) {
            it->cursor = sent;
            it->gap = true;
            return;
        }
        it->cursor = scan.cursor;
        if (!scan.hasMore)
            return;
    }
}

void ServerPrivate::resumeEventStreams(const QString &sessionId)
{
    const SessionPtr s = sessions.value(sessionId);
    if (!s)
        return;
    const QStringList keys = s->streams.keys();
    for (const QString &key : keys) {
        const auto it = s->streams.find(key);
        if (it == s->streams.end() || !it->gap)
            continue;
        it->gap = false;
        deliverEventStream(s, key);
    }
}

void ServerPrivate::endEventStreams(Session &session)
{
    // As endListens(): a completion result, then notifications/cancelled.
    const auto streams = std::exchange(session.streams, { });
    for (const auto &stream : streams) {
        stream.reply(JsonRpc::result(
                stream.id,
                QJsonObject{ { QStringLiteral("_meta"), subscriptionMeta(stream.id) } }));
        notify(session, QStringLiteral("notifications/cancelled"),
               QJsonObject{ { QStringLiteral("requestId"), stream.id } });
    }
}

void ServerPrivate::terminateGoneEventStreams()
{
    const auto types = currentCatalog()->eventTypes;
    const auto all = sessions;
    for (const SessionPtr &s : all) {
        const QStringList keys = s->streams.keys();
        for (const QString &key : keys) {
            const auto it = s->streams.find(key);
            if (it == s->streams.end() || types.contains(it->name))
                continue;
            const Session::EventStream stream = std::move(*it);
            s->streams.erase(it);
            notifyStream(
                    *s, stream, QStringLiteral("notifications/events/terminated"),
                    QJsonObject{
                            { QStringLiteral("error"),
                              QJsonObject{ { QStringLiteral("code"), JsonRpc::NotFound },
                                           { QStringLiteral("message"),
                                             QStringLiteral("The event type '%1' is gone: "
                                                            "its source was destroyed")
                                                     .arg(stream.name) },
                                           { QStringLiteral("data"),
                                             QJsonObject{ { QStringLiteral("kind"),
                                                            QStringLiteral("event") } } } } } });
            stream.reply(JsonRpc::result(
                    stream.id,
                    QJsonObject{ { QStringLiteral("_meta"), subscriptionMeta(stream.id) } }));
        }
    }
}

void ServerPrivate::eventTypesChanged()
{
    scheduleListChanged(QStringLiteral("notifications/events/list_changed"));
    // The catalog is already the new one; the streams belong to the sessions' thread.
    ioLink->run([this] { terminateGoneEventStreams(); });
}

} // namespace Sonde
