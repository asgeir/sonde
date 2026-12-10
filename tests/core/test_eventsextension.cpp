// MCP's Events extension on the local socket (design 0075): events/list, events/poll and
// events/stream against raw JSON-RPC, one test per row of the cursor table, the filters,
// hasMore, heartbeats, a destroyed source, the stream limit and back-pressure.

#include <sonde/eventsource.h>
#include <sonde/server.h>

#include "testsupport.h"

#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtNetwork/QLocalSocket>

#include <gtest/gtest.h>

using namespace Sonde;
using namespace SondeTest;

namespace {

/// @brief The _meta key tagging a notification with its stream.
constexpr QLatin1StringView kSubscriptionId("io.modelcontextprotocol/subscriptionId");

/// @brief @p params with the _meta a 2026-07-28 client puts in every request.
QJsonObject withMeta(QJsonObject params = { })
{
    params.insert(QStringLiteral("_meta"),
                  QJsonObject{ { QStringLiteral("io.modelcontextprotocol/protocolVersion"),
                                 QStringLiteral("2026-07-28") },
                               { QStringLiteral("io.modelcontextprotocol/clientCapabilities"),
                                 QJsonObject() } });
    return params;
}

/// @brief The JSON-RPC error of @p response (empty if it isn't one).
QJsonObject errorOf(const QJsonObject &response)
{
    return response.value(QStringLiteral("error")).toObject();
}

/// @brief The result object of @p response.
QJsonObject resultOf(const QJsonObject &response)
{
    return response.value(QStringLiteral("result")).toObject();
}

/// @brief The params of @p notification.
QJsonObject paramsOf(const QJsonObject &notification)
{
    return notification.value(QStringLiteral("params")).toObject();
}

/// @brief The subscription id @p notification is tagged with.
int subscriptionOf(const QJsonObject &notification)
{
    return paramsOf(notification)
            .value(QStringLiteral("_meta"))
            .toObject()
            .value(kSubscriptionId)
            .toInt(-1);
}

/// @brief The messages of each event in @p events (event occurrences).
QStringList messagesOf(const QJsonArray &events)
{
    QStringList out;
    for (const auto &e : events) {
        out << e.toObject()
                        .value(QStringLiteral("data"))
                        .toObject()
                        .value(QStringLiteral("message"))
                        .toString();
    }
    return out;
}

/// @brief A server on a unique local socket with an event source of its own.
class EventsExtensionTest : public ::testing::Test
{
protected:
    /// @brief Adds the source, and starts listening.
    void SetUp() override
    {
        source = new EventSource(QStringLiteral("orders"), QStringLiteral("orders placed"));
        server.addEventSource(source);
        name = uniqueName(QStringLiteral("events-ext"));
        ASSERT_TRUE(server.listenLocal(name));
    }

    /// @brief events/poll for the orders type from @p cursor (null: from now).
    QJsonObject poll(LocalClient &c, const QJsonValue &cursor, QJsonObject more = { })
    {
        more.insert(QStringLiteral("name"), QStringLiteral("orders"));
        more.insert(QStringLiteral("cursor"), cursor);
        return c.request(QStringLiteral("events/poll"), withMeta(more));
    }

    /// @brief Emits an orders event with @p message, and lets the server take it.
    void emitOrder(const QString &message, LogLevel level = LogLevel::Info,
                   const QString &category = { })
    {
        source->emitEvent(level, message, category, { { QStringLiteral("n"), message } });
    }

    /// @brief The notifications of @p c from @p from with @p method.
    static QList<QJsonObject> notificationsOf(const LocalClient &c, const QString &method,
                                              qsizetype from = 0)
    {
        QList<QJsonObject> out;
        for (qsizetype i = from; i < c.notifications().size(); ++i) {
            if (c.notifications().at(i).value(QStringLiteral("method")).toString() == method)
                out << c.notifications().at(i);
        }
        return out;
    }

    Server server; ///< The server under test.
    EventSource *source = nullptr; ///< Its "orders" source (owned by the server).
    QString name; ///< Its socket name.
};

} // namespace

TEST_F(EventsExtensionTest, DiscoverDeclaresTheExtension)
{
    LocalClient c(name);
    const QJsonObject events = resultOf(c.request(QStringLiteral("server/discover"), withMeta()))
                                       .value(QStringLiteral("capabilities"))
                                       .toObject()
                                       .value(QStringLiteral("extensions"))
                                       .toObject()
                                       .value(QStringLiteral("io.modelcontextprotocol/events"))
                                       .toObject();
    EXPECT_TRUE(events.value(QStringLiteral("listChanged")).toBool());
}

TEST_F(EventsExtensionTest, EachSourceIsAnEventType)
{
    LocalClient c(name);
    const QJsonObject r = resultOf(c.request(QStringLiteral("events/list"), withMeta()));
    EXPECT_EQ(r.value(QStringLiteral("resultType")).toString(), QStringLiteral("complete"));
    QJsonObject orders;
    for (const auto &t : r.value(QStringLiteral("events")).toArray()) {
        if (t.toObject().value(QStringLiteral("name")).toString() == QLatin1StringView("orders"))
            orders = t.toObject();
    }
    ASSERT_FALSE(orders.isEmpty()) << QJsonDocument(r).toJson().toStdString();
    EXPECT_EQ(orders.value(QStringLiteral("description")).toString(),
              QStringLiteral("orders placed"));
    EXPECT_EQ(orders.value(QStringLiteral("delivery")).toArray(),
              (QJsonArray{ QStringLiteral("poll"), QStringLiteral("push") }));
    const QJsonObject args = orders.value(QStringLiteral("inputSchema"))
                                     .toObject()
                                     .value(QStringLiteral("properties"))
                                     .toObject();
    EXPECT_EQ(args.keys(),
              (QStringList{ QStringLiteral("category"), QStringLiteral("contains"),
                            QStringLiteral("minLevel"), QStringLiteral("regex") }));
    // A source of the application's own says nothing of its data but that it is an object.
    EXPECT_EQ(orders.value(QStringLiteral("payloadSchema"))
                      .toObject()
                      .value(QStringLiteral("properties"))
                      .toObject()
                      .value(QStringLiteral("data"))
                      .toObject(),
              (QJsonObject{ { QStringLiteral("type"), QStringLiteral("object") } }));
}

TEST_F(EventsExtensionTest, ALegacyClientHasNoEventsMethods)
{
    LocalClient c(name);
    c.initialize();
    EXPECT_EQ(
            errorOf(c.request(QStringLiteral("events/list"))).value(QStringLiteral("code")).toInt(),
            -32601);
}

TEST_F(EventsExtensionTest, ANullCursorStartsFromNow)
{
    LocalClient c(name);
    emitOrder(QStringLiteral("before"));
    const QJsonObject first = resultOf(poll(c, QJsonValue::Null));
    EXPECT_TRUE(first.value(QStringLiteral("events")).toArray().isEmpty());
    EXPECT_FALSE(first.value(QStringLiteral("truncated")).toBool());
    EXPECT_EQ(first.value(QStringLiteral("nextPollMs")).toInt(), 5000);

    emitOrder(QStringLiteral("after"));
    const QJsonObject next = resultOf(poll(c, first.value(QStringLiteral("cursor"))));
    const QJsonArray events = next.value(QStringLiteral("events")).toArray();
    EXPECT_EQ(messagesOf(events), QStringList{ QStringLiteral("after") });
    EXPECT_FALSE(next.value(QStringLiteral("truncated")).toBool());
    EXPECT_EQ(next.value(QStringLiteral("nextPollMs")).toInt(), 1000);
    const QJsonObject e = events.first().toObject();
    EXPECT_EQ(e.value(QStringLiteral("name")).toString(), QStringLiteral("orders"));
    EXPECT_TRUE(e.value(QStringLiteral("timestamp")).toString().endsWith(QLatin1Char('Z')));
    EXPECT_EQ(e.value(QStringLiteral("eventId")).toString(),
              next.value(QStringLiteral("cursor")).toString()); // the newest looked at
    EXPECT_EQ(e.value(QStringLiteral("data"))
                      .toObject()
                      .value(QStringLiteral("data"))
                      .toObject()
                      .value(QStringLiteral("n"))
                      .toString(),
              QStringLiteral("after"));
}

TEST_F(EventsExtensionTest, ACursorOlderThanTheBufferDeliversWhatIsLeftAsTruncated)
{
    LocalClient c(name);
    server.setEventBufferCapacity(3);
    const QJsonValue cursor = resultOf(poll(c, QJsonValue::Null)).value(QStringLiteral("cursor"));
    for (int i = 1; i <= 5; ++i)
        emitOrder(QStringLiteral("o%1").arg(i));
    const QJsonObject r = resultOf(poll(c, cursor));
    EXPECT_TRUE(r.value(QStringLiteral("truncated")).toBool());
    EXPECT_EQ(messagesOf(r.value(QStringLiteral("events")).toArray()),
              (QStringList{ QStringLiteral("o3"), QStringLiteral("o4"), QStringLiteral("o5") }));
}

TEST_F(EventsExtensionTest, ACursorFromAnotherRunDeliversTheWholeBufferAsTruncated)
{
    LocalClient c(name);
    emitOrder(QStringLiteral("o1"));
    emitOrder(QStringLiteral("o2"));
    const QJsonObject r = resultOf(poll(c, QStringLiteral("0123456789abcdef:1")));
    EXPECT_TRUE(r.value(QStringLiteral("truncated")).toBool());
    EXPECT_EQ(messagesOf(r.value(QStringLiteral("events")).toArray()),
              (QStringList{ QStringLiteral("o1"), QStringLiteral("o2") }));
}

TEST_F(EventsExtensionTest, ACursorLaterThanAnyEventIsFromNow)
{
    LocalClient c(name);
    const QString instance = resultOf(poll(c, QJsonValue::Null))
                                     .value(QStringLiteral("cursor"))
                                     .toString()
                                     .section(QLatin1Char(':'), 0, 0);
    emitOrder(QStringLiteral("o1"));
    const QJsonObject r = resultOf(poll(c, instance + QStringLiteral(":999999")));
    EXPECT_TRUE(r.value(QStringLiteral("events")).toArray().isEmpty());
    EXPECT_FALSE(r.value(QStringLiteral("truncated")).toBool());
}

TEST_F(EventsExtensionTest, ACursorNotOfThisFormIsInvalid)
{
    LocalClient c(name);
    EXPECT_EQ(errorOf(poll(c, QStringLiteral("nope"))).value(QStringLiteral("code")).toInt(),
              -32602);
    EXPECT_EQ(errorOf(poll(c, 42)).value(QStringLiteral("code")).toInt(), -32602);
}

TEST_F(EventsExtensionTest, MaxAgeSkipsOlderEventsAsTruncated)
{
    LocalClient c(name);
    const QJsonValue cursor = resultOf(poll(c, QJsonValue::Null)).value(QStringLiteral("cursor"));
    Event old;
    old.timestamp = QDateTime::currentDateTime().addSecs(-3600);
    old.source = QStringLiteral("orders");
    old.message = QStringLiteral("an hour ago");
    Q_EMIT source->eventOccurred(old);
    emitOrder(QStringLiteral("now"));
    const QJsonObject r = resultOf(poll(c, cursor, { { QStringLiteral("maxAgeMs"), 60000 } }));
    EXPECT_TRUE(r.value(QStringLiteral("truncated")).toBool());
    EXPECT_EQ(messagesOf(r.value(QStringLiteral("events")).toArray()),
              QStringList{ QStringLiteral("now") });
}

TEST_F(EventsExtensionTest, ArgumentsFilterAndTheCursorPassesWhatTheyDropped)
{
    LocalClient c(name);
    const QJsonValue cursor = resultOf(poll(c, QJsonValue::Null)).value(QStringLiteral("cursor"));
    emitOrder(QStringLiteral("small"), LogLevel::Info, QStringLiteral("retail"));
    emitOrder(QStringLiteral("large"), LogLevel::Warning, QStringLiteral("retail"));
    emitOrder(QStringLiteral("bulk"), LogLevel::Warning, QStringLiteral("wholesale"));
    emitOrder(QStringLiteral("quiet"), LogLevel::Debug, QStringLiteral("retail"));

    const auto filtered = [&](const QJsonObject &arguments) {
        return resultOf(poll(c, cursor, { { QStringLiteral("arguments"), arguments } }));
    };
    EXPECT_EQ(messagesOf(filtered({ { QStringLiteral("minLevel"), QStringLiteral("warning") } })
                                 .value(QStringLiteral("events"))
                                 .toArray()),
              (QStringList{ QStringLiteral("large"), QStringLiteral("bulk") }));
    const QJsonObject retail = filtered({ { QStringLiteral("category"), QStringLiteral("retail") },
                                          { QStringLiteral("contains"), QStringLiteral("ar") } });
    EXPECT_EQ(messagesOf(retail.value(QStringLiteral("events")).toArray()),
              QStringList{ QStringLiteral("large") });
    // The newest event looked at, though it didn't match: the next poll needn't scan it.
    const QJsonArray all = resultOf(poll(c, cursor)).value(QStringLiteral("events")).toArray();
    ASSERT_EQ(all.size(), 4);
    EXPECT_EQ(retail.value(QStringLiteral("cursor")).toString(),
              all.last().toObject().value(QStringLiteral("eventId")).toString());
    EXPECT_EQ(messagesOf(filtered({ { QStringLiteral("regex"), QStringLiteral("^b") } })
                                 .value(QStringLiteral("events"))
                                 .toArray()),
              QStringList{ QStringLiteral("bulk") });
}

TEST_F(EventsExtensionTest, MaxEventsLeavesTheRestForTheNextPoll)
{
    LocalClient c(name);
    const QJsonValue cursor = resultOf(poll(c, QJsonValue::Null)).value(QStringLiteral("cursor"));
    for (int i = 1; i <= 3; ++i)
        emitOrder(QStringLiteral("o%1").arg(i));
    const QJsonObject first = resultOf(poll(c, cursor, { { QStringLiteral("maxEvents"), 2 } }));
    EXPECT_TRUE(first.value(QStringLiteral("hasMore")).toBool());
    EXPECT_EQ(messagesOf(first.value(QStringLiteral("events")).toArray()),
              (QStringList{ QStringLiteral("o1"), QStringLiteral("o2") }));
    const QJsonObject rest = resultOf(
            poll(c, first.value(QStringLiteral("cursor")), { { QStringLiteral("maxEvents"), 2 } }));
    EXPECT_FALSE(rest.value(QStringLiteral("hasMore")).toBool());
    EXPECT_EQ(messagesOf(rest.value(QStringLiteral("events")).toArray()),
              QStringList{ QStringLiteral("o3") });
}

TEST_F(EventsExtensionTest, BadSubscriptionsAreErrors)
{
    LocalClient c(name);
    const QJsonObject unknown =
            errorOf(c.request(QStringLiteral("events/poll"),
                              withMeta({ { QStringLiteral("name"), QStringLiteral("nothing") },
                                         { QStringLiteral("cursor"), QJsonValue::Null } })));
    EXPECT_EQ(unknown.value(QStringLiteral("code")).toInt(), -32023);
    EXPECT_EQ(unknown.value(QStringLiteral("data")).toObject().value(QStringLiteral("kind")),
              QStringLiteral("event"));
    EXPECT_EQ(errorOf(poll(c, QJsonValue::Null,
                           { { QStringLiteral("arguments"),
                               QJsonObject{ { QStringLiteral("sources"), QJsonArray() } } } }))
                      .value(QStringLiteral("code"))
                      .toInt(),
              -32602);
    EXPECT_EQ(errorOf(poll(c, QJsonValue::Null,
                           { { QStringLiteral("arguments"),
                               QJsonObject{ { QStringLiteral("regex"), QStringLiteral("(") } } } }))
                      .value(QStringLiteral("code"))
                      .toInt(),
              -32602);
    EXPECT_EQ(
            errorOf(c.request(QStringLiteral("events/stream"),
                              withMeta({ { QStringLiteral("name"), QStringLiteral("nothing") } })))
                    .value(QStringLiteral("code"))
                    .toInt(),
            -32023);
}

TEST_F(EventsExtensionTest, AStreamSendsActiveThenTheBacklogThenEachEvent)
{
    LocalClient c(name);
    const QJsonValue cursor = resultOf(poll(c, QJsonValue::Null)).value(QStringLiteral("cursor"));
    emitOrder(QStringLiteral("o1"));
    const int stream =
            c.sendRequest(QStringLiteral("events/stream"),
                          withMeta({ { QStringLiteral("name"), QStringLiteral("orders") },
                                     { QStringLiteral("cursor"), cursor },
                                     { QStringLiteral("heartbeatMs"), 1000 } }));
    ASSERT_TRUE(c.waitForNotification(QStringLiteral("notifications/events/event")));
    const QList<QJsonObject> active =
            notificationsOf(c, QStringLiteral("notifications/events/active"));
    ASSERT_EQ(active.size(), 1);
    EXPECT_EQ(subscriptionOf(active.first()), stream);
    EXPECT_FALSE(paramsOf(active.first()).value(QStringLiteral("truncated")).toBool());
    EXPECT_EQ(paramsOf(active.first()).value(QStringLiteral("heartbeatMs")).toInt(),
              5000); // held to 5 s at least (decision 4)
    EXPECT_EQ(c.notifications().indexOf(active.first()),
              c.notifications().indexOf(
                      notificationsOf(c, QStringLiteral("notifications/events/event")).first())
                      - 1);

    const qsizetype from = c.notifications().size();
    emitOrder(QStringLiteral("o2"));
    ASSERT_TRUE(c.waitForNotification(QStringLiteral("notifications/events/event"), 3000, from));
    const QJsonObject live =
            notificationsOf(c, QStringLiteral("notifications/events/event"), from).first();
    EXPECT_EQ(subscriptionOf(live), stream);
    const QJsonObject p = paramsOf(live);
    EXPECT_EQ(p.value(QStringLiteral("cursor")).toString(), p.value(QStringLiteral("eventId")));
    EXPECT_EQ(p.value(QStringLiteral("data")).toObject().value(QStringLiteral("message")),
              QStringLiteral("o2"));
    EXPECT_EQ(messagesOf(QJsonArray{ paramsOf(
                      notificationsOf(c, QStringLiteral("notifications/events/event")).first()) }),
              QStringList{ QStringLiteral("o1") });
}

TEST_F(EventsExtensionTest, ACancelledStreamGetsNoAnswerAndNoMoreEvents)
{
    LocalClient c(name);
    const int stream =
            c.sendRequest(QStringLiteral("events/stream"),
                          withMeta({ { QStringLiteral("name"), QStringLiteral("orders") } }));
    ASSERT_TRUE(c.waitForNotification(QStringLiteral("notifications/events/active")));
    c.notify(QStringLiteral("notifications/cancelled"),
             { { QStringLiteral("requestId"), stream } });
    // The cancellation is handled before this answer, and so is the event emitted after it.
    ASSERT_TRUE(c.request(QStringLiteral("events/list"), withMeta())
                        .contains(QStringLiteral("result")));
    const qsizetype from = c.notifications().size();
    emitOrder(QStringLiteral("after"));
    ASSERT_TRUE(c.request(QStringLiteral("events/list"), withMeta())
                        .contains(QStringLiteral("result")));
    EXPECT_TRUE(notificationsOf(c, QStringLiteral("notifications/events/event"), from).isEmpty());
    EXPECT_EQ(c.waitForResponse(stream, 0), QJsonObject());
}

TEST_F(EventsExtensionTest, AQuietStreamGetsHeartbeats)
{
    LocalClient c(name);
    const int stream =
            c.sendRequest(QStringLiteral("events/stream"),
                          withMeta({ { QStringLiteral("name"), QStringLiteral("orders") },
                                     { QStringLiteral("heartbeatMs"), 5000 } }));
    ASSERT_TRUE(c.waitForNotification(QStringLiteral("notifications/events/active")));
    const QString cursor =
            paramsOf(notificationsOf(c, QStringLiteral("notifications/events/active")).first())
                    .value(QStringLiteral("cursor"))
                    .toString();
    ASSERT_TRUE(c.waitForNotification(QStringLiteral("notifications/events/heartbeat"), 15000));
    const QJsonObject beat =
            notificationsOf(c, QStringLiteral("notifications/events/heartbeat")).first();
    EXPECT_EQ(subscriptionOf(beat), stream);
    EXPECT_EQ(paramsOf(beat).value(QStringLiteral("cursor")).toString(), cursor);
}

TEST_F(EventsExtensionTest, ADestroyedSourceEndsItsStreamsAndChangesTheList)
{
    LocalClient c(name);
    const int listen = c.sendRequest(
            QStringLiteral("subscriptions/listen"),
            withMeta({ { QStringLiteral("notifications"),
                         QJsonObject{ { QStringLiteral("eventsListChanged"), true } } } }));
    ASSERT_TRUE(c.waitForNotification(QStringLiteral("notifications/subscriptions/acknowledged")));
    // Found by its method: another notification may come after it before this reads them.
    EXPECT_TRUE(
            paramsOf(notificationsOf(c, QStringLiteral("notifications/subscriptions/acknowledged"))
                             .first())
                    .value(QStringLiteral("notifications"))
                    .toObject()
                    .value(QStringLiteral("eventsListChanged"))
                    .toBool());
    const int stream =
            c.sendRequest(QStringLiteral("events/stream"),
                          withMeta({ { QStringLiteral("name"), QStringLiteral("orders") } }));
    ASSERT_TRUE(c.waitForNotification(QStringLiteral("notifications/events/active")));
    const qsizetype from = c.notifications().size();

    delete source;
    source = nullptr;
    ASSERT_TRUE(
            c.waitForNotification(QStringLiteral("notifications/events/terminated"), 3000, from));
    const QJsonObject terminated =
            notificationsOf(c, QStringLiteral("notifications/events/terminated"), from).first();
    EXPECT_EQ(subscriptionOf(terminated), stream);
    const QJsonObject error = paramsOf(terminated).value(QStringLiteral("error")).toObject();
    EXPECT_EQ(error.value(QStringLiteral("code")).toInt(), -32023);
    EXPECT_EQ(error.value(QStringLiteral("data")).toObject().value(QStringLiteral("kind")),
              QStringLiteral("event"));
    EXPECT_TRUE(resultOf(c.waitForResponse(stream)).contains(QStringLiteral("_meta")));
    ASSERT_TRUE(
            c.waitForNotification(QStringLiteral("notifications/events/list_changed"), 3000, from));
    EXPECT_EQ(subscriptionOf(
                      notificationsOf(c, QStringLiteral("notifications/events/list_changed"), from)
                              .first()),
              listen);
}

TEST_F(EventsExtensionTest, TheServerEndsAStreamWithAResultAndACancellation)
{
    LocalClient c(name);
    const int stream =
            c.sendRequest(QStringLiteral("events/stream"),
                          withMeta({ { QStringLiteral("name"), QStringLiteral("orders") } }));
    ASSERT_TRUE(c.waitForNotification(QStringLiteral("notifications/events/active")));
    const qsizetype from = c.notifications().size();
    ASSERT_EQ(server.sessions().size(), 1);
    EXPECT_TRUE(server.endSession(server.sessions().constFirst().id));
    const QJsonObject done = resultOf(c.waitForResponse(stream));
    EXPECT_EQ(done.value(QStringLiteral("_meta")).toObject().value(kSubscriptionId).toInt(),
              stream);
    ASSERT_TRUE(c.waitForNotification(QStringLiteral("notifications/cancelled"), 3000, from));
    EXPECT_EQ(paramsOf(notificationsOf(c, QStringLiteral("notifications/cancelled"), from).first())
                      .value(QStringLiteral("requestId"))
                      .toInt(),
              stream);
}

TEST_F(EventsExtensionTest, StreamsHaveALimitOfTheirOwn)
{
    ServerLimits l = server.limits();
    l.maxConcurrentToolCalls = 2;
    server.setLimits(l);
    LocalClient c(name);
    const QJsonObject params = withMeta({ { QStringLiteral("name"), QStringLiteral("orders") } });
    c.sendRequest(QStringLiteral("events/stream"), params);
    c.sendRequest(QStringLiteral("events/stream"), params);
    const QJsonObject third = errorOf(c.request(QStringLiteral("events/stream"), params));
    EXPECT_EQ(third.value(QStringLiteral("code")).toInt(), -32025);
    EXPECT_EQ(third.value(QStringLiteral("message")).toString(),
              QStringLiteral("Too many open event streams on this connection (2); end one with "
                             "notifications/cancelled"));
    EXPECT_EQ(third.value(QStringLiteral("data")).toObject(),
              (QJsonObject{ { QStringLiteral("limit"), QStringLiteral("subscriptions") },
                            { QStringLiteral("max"), 2 } }));
    // Calls aren't counted with them.
    EXPECT_TRUE(c.request(QStringLiteral("events/list"), withMeta())
                        .contains(QStringLiteral("result")));
}

namespace {

/// @brief What a raw client that stops reading gets from a stream of @p sent events, each
///        1 KB, with the event buffer holding @p capacity: the stream's notifications in order.
QList<QJsonObject> streamWithoutReading(Server &server, EventSource *source, const QString &name,
                                        int sent, int capacity)
{
    ServerLimits l = server.limits();
    l.maxPendingWriteBytes = 4096;
    server.setLimits(l);
    server.setEventBufferCapacity(capacity);

    QLocalSocket socket;
    socket.connectToServer(name);
    EXPECT_TRUE(socket.waitForConnected(3000));
    QByteArray got;
    socket.write(QJsonDocument(
                         QJsonObject{ { QStringLiteral("jsonrpc"), QStringLiteral("2.0") },
                                      { QStringLiteral("id"), 1 },
                                      { QStringLiteral("method"), QStringLiteral("events/stream") },
                                      { QStringLiteral("params"),
                                        withMeta({ { QStringLiteral("name"),
                                                     QStringLiteral("orders") } }) } })
                         .toJson(QJsonDocument::Compact)
                 + '\n');
    EXPECT_TRUE(waitUntil([&] {
        got += socket.readAll();
        return got.contains("notifications/events/active");
    }));

    // Stop reading: Qt keeps at most a byte, so the operating system's buffer fills, then
    // Sonde's own above the mark.
    socket.setReadBufferSize(1);
    const QString filler(1000, QLatin1Char('x'));
    for (int i = 1; i <= sent; ++i)
        source->emitEvent(LogLevel::Info, QStringLiteral("%1 ").arg(i) + filler);
    spin(200);

    // Read everything, until the last event has come.
    socket.setReadBufferSize(0);
    const QByteArray last = QStringLiteral("\"message\":\"%1 ").arg(sent).toUtf8();
    EXPECT_TRUE(waitUntil(
            [&] {
                got += socket.readAll();
                return got.contains(last);
            },
            20000))
            << got.size() << " bytes read";
    QList<QJsonObject> out;
    for (const QByteArray &line : got.split('\n')) {
        const QJsonObject m = QJsonDocument::fromJson(line).object();
        if (m.value(QStringLiteral("method"))
                    .toString()
                    .startsWith(QLatin1StringView("notifications/events/")))
            out << m;
    }
    return out;
}

/// @brief The number at the start of each event's message in @p messages.
QList<int> numbersOf(const QList<QJsonObject> &messages)
{
    QList<int> out;
    for (const QJsonObject &m : messages) {
        if (m.value(QStringLiteral("method")).toString()
            == QLatin1StringView("notifications/events/event")) {
            out << paramsOf(m)
                            .value(QStringLiteral("data"))
                            .toObject()
                            .value(QStringLiteral("message"))
                            .toString()
                            .section(QLatin1Char(' '), 0, 0)
                            .toInt();
        }
    }
    return out;
}

} // namespace

TEST_F(EventsExtensionTest, AClientThatDoesntReadGetsEveryEventTheBufferStillHas)
{
    constexpr int kSent = 3000;
    const QList<QJsonObject> got = streamWithoutReading(server, source, name, kSent, 5000);
    QList<int> expected;
    for (int i = 1; i <= kSent; ++i)
        expected << i;
    EXPECT_EQ(numbersOf(got), expected); // all, once each, in order
    for (const QJsonObject &m : got) {
        if (m.value(QStringLiteral("method")).toString()
            == QLatin1StringView("notifications/events/active")) {
            EXPECT_FALSE(paramsOf(m).value(QStringLiteral("truncated")).toBool());
        }
    }
}

TEST_F(EventsExtensionTest, AClientThatDoesntReadIsToldWhatTheBufferDropped)
{
    constexpr int kSent = 3000;
    const QList<QJsonObject> got = streamWithoutReading(server, source, name, kSent, 100);
    const QList<int> numbers = numbersOf(got);
    ASSERT_FALSE(numbers.isEmpty());
    EXPECT_LT(numbers.size(), kSent);
    EXPECT_EQ(numbers.constLast(), kSent);
    // Each jump in the numbers comes after an `active` saying the stream was truncated.
    int previous = 0;
    bool truncated = false;
    for (const QJsonObject &m : got) {
        const QString method = m.value(QStringLiteral("method")).toString();
        if (method == QLatin1StringView("notifications/events/active")) {
            truncated = paramsOf(m).value(QStringLiteral("truncated")).toBool();
            continue;
        }
        const int n = numbersOf({ m }).value(0);
        if (n == 0)
            continue;
        if (n != previous + 1) {
            EXPECT_TRUE(truncated) << "a gap from " << previous << " to " << n << " unannounced";
        }
        truncated = false;
        previous = n;
    }
}
