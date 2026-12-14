// MCP 2026-07-28 on the local socket (design 0073): requests that carry their version, no
// handshake, server/discover, the fields every result gets, approval per connection, and
// subscriptions/listen. One test per row of 0073's table that Sonde had to change.

#include <sonde/server.h>

#include "testsupport.h"

#include <QtCore/QJsonArray>

#include <algorithm>

#include <gtest/gtest.h>

using namespace Sonde;
using namespace SondeTest;

namespace {

/// @brief The protocol version without a handshake.
constexpr QLatin1StringView kVersion("2026-07-28");
/// @brief The _meta key tagging a notification with its listen.
constexpr QLatin1StringView kSubscriptionId("io.modelcontextprotocol/subscriptionId");

/// @brief The _meta a 2026-07-28 client puts in every request.
QJsonObject modernMeta(const QString &version = QString(kVersion))
{
    return { { QStringLiteral("io.modelcontextprotocol/protocolVersion"), version },
             { QStringLiteral("io.modelcontextprotocol/clientCapabilities"), QJsonObject() },
             { QStringLiteral("io.modelcontextprotocol/clientInfo"),
               QJsonObject{ { QStringLiteral("name"), QStringLiteral("modern-gtest") },
                            { QStringLiteral("version"), QStringLiteral("2.0") } } } };
}

/// @brief @p params with the 2026-07-28 _meta added.
QJsonObject withMeta(QJsonObject params = { }, const QJsonObject &meta = modernMeta())
{
    params.insert(QStringLiteral("_meta"), meta);
    return params;
}

/// @brief The JSON-RPC error code of @p response (0 if it isn't an error).
int errorCode(const QJsonObject &response)
{
    return response.value(QStringLiteral("error")).toObject().value(QStringLiteral("code")).toInt();
}

/// @brief The result object of @p response.
QJsonObject resultOf(const QJsonObject &response)
{
    return response.value(QStringLiteral("result")).toObject();
}

/// @brief A server on a unique local socket, with one tool and one resource.
class ModernTest : public ::testing::Test
{
protected:
    /// @brief Adds the tool and the resource, and starts listening.
    void SetUp() override
    {
        server.setServerInfo(QStringLiteral("modern-app"), QStringLiteral("3.1"));
        server.setInstructions(QStringLiteral("Look, don't touch."));
        ToolDefinition def;
        def.name = QStringLiteral("echo");
        server.addTool(def, [](const QJsonObject &) { return ToolResult::text("hi"); });
        ResourceDefinition res;
        res.uri = QStringLiteral("app://state");
        server.addResource(res, [](const QString &) {
            return ResourceContents::fromText(QStringLiteral("state"), QString());
        });
        name = uniqueName(QStringLiteral("modern"));
        ASSERT_TRUE(server.listenLocal(name));
    }

    /// @brief Collects each request the approval is asked, without answering it.
    void collectRequests()
    {
        server.setSessionApproval([this](const SessionRequest &r) { requests << r; });
    }

    Server server; ///< The server under test.
    QString name; ///< Its socket name.
    QList<SessionRequest> requests; ///< What its approval was asked.
};

} // namespace

TEST_F(ModernTest, DiscoverDescribesTheServer)
{
    LocalClient c(name);
    const QJsonObject r = resultOf(c.request(QStringLiteral("server/discover"), withMeta()));
    EXPECT_EQ(r.value(QStringLiteral("supportedVersions")).toArray(), QJsonArray{ kVersion });
    EXPECT_EQ(r.value(QStringLiteral("instructions")).toString(),
              QStringLiteral("Look, don't touch."));
    const QJsonObject caps = r.value(QStringLiteral("capabilities")).toObject();
    EXPECT_TRUE(caps.contains(QStringLiteral("tools")));
    EXPECT_TRUE(caps.contains(QStringLiteral("resources")));
    EXPECT_FALSE(caps.contains(QStringLiteral("logging"))); // decision 4
    EXPECT_EQ(r.value(QStringLiteral("resultType")).toString(), QStringLiteral("complete"));
    EXPECT_EQ(r.value(QStringLiteral("ttlMs")).toInt(-1), 0);
    EXPECT_EQ(r.value(QStringLiteral("cacheScope")).toString(), QStringLiteral("private"));
    const QJsonObject info = r.value(QStringLiteral("_meta"))
                                     .toObject()
                                     .value(QStringLiteral("io.modelcontextprotocol/serverInfo"))
                                     .toObject();
    EXPECT_EQ(info.value(QStringLiteral("name")).toString(), QStringLiteral("modern-app"));
    EXPECT_EQ(info.value(QStringLiteral("version")).toString(), QStringLiteral("3.1"));
}

TEST_F(ModernTest, ARequestMissingARequiredFieldIsInvalid)
{
    LocalClient c(name);
    // Without _meta, server/discover is still a 2026-07-28 method: invalid, not unknown.
    EXPECT_EQ(errorCode(c.request(QStringLiteral("server/discover"))), -32602);
    QJsonObject noCaps = modernMeta();
    noCaps.remove(QStringLiteral("io.modelcontextprotocol/clientCapabilities"));
    EXPECT_EQ(errorCode(c.request(QStringLiteral("tools/list"), withMeta({ }, noCaps))), -32602);
    QJsonObject badVersion = modernMeta();
    badVersion.insert(QStringLiteral("io.modelcontextprotocol/protocolVersion"), 20260728);
    EXPECT_EQ(errorCode(c.request(QStringLiteral("tools/list"), withMeta({ }, badVersion))),
              -32602);
}

TEST_F(ModernTest, AnUnsupportedVersionGetsTheVersionsSondeSpeaks)
{
    LocalClient c(name);
    const QJsonObject r = c.request(QStringLiteral("server/discover"),
                                    withMeta({ }, modernMeta(QStringLiteral("2027-01-01"))));
    EXPECT_EQ(errorCode(r), -32022);
    const QJsonObject data =
            r.value(QStringLiteral("error")).toObject().value(QStringLiteral("data")).toObject();
    EXPECT_EQ(data.value(QStringLiteral("supported")).toArray(), QJsonArray{ kVersion });
    EXPECT_EQ(data.value(QStringLiteral("requested")).toString(), QStringLiteral("2027-01-01"));
}

TEST_F(ModernTest, RequestsNeedNoHandshake)
{
    LocalClient c(name);
    const QJsonObject list = resultOf(c.request(QStringLiteral("tools/list"), withMeta()));
    EXPECT_EQ(list.value(QStringLiteral("tools")).toArray().size(), 1);
    EXPECT_EQ(list.value(QStringLiteral("resultType")).toString(), QStringLiteral("complete"));
    EXPECT_EQ(list.value(QStringLiteral("ttlMs")).toInt(-1), 0);
    EXPECT_EQ(list.value(QStringLiteral("cacheScope")).toString(), QStringLiteral("private"));

    const QJsonObject call =
            resultOf(c.request(QStringLiteral("tools/call"),
                               withMeta({ { QStringLiteral("name"), QStringLiteral("echo") } })));
    EXPECT_EQ(call.value(QStringLiteral("resultType")).toString(), QStringLiteral("complete"));
    EXPECT_FALSE(call.contains(QStringLiteral("ttlMs"))); // only lists and reads have them
    EXPECT_TRUE(call.value(QStringLiteral("_meta"))
                        .toObject()
                        .contains(QStringLiteral("io.modelcontextprotocol/serverInfo")));

    const QJsonObject read = resultOf(
            c.request(QStringLiteral("resources/read"),
                      withMeta({ { QStringLiteral("uri"), QStringLiteral("app://state") } })));
    EXPECT_EQ(read.value(QStringLiteral("cacheScope")).toString(), QStringLiteral("private"));

    const QList<SessionInfo> sessions = server.sessions();
    ASSERT_EQ(sessions.size(), 1);
    EXPECT_EQ(sessions.constFirst().protocolVersion, kVersion);
    EXPECT_EQ(sessions.constFirst().clientInfo.value(QStringLiteral("name")).toString(),
              QStringLiteral("modern-gtest"));
}

TEST_F(ModernTest, AResourceATemplateHasNotIsInvalidParams)
{
    ResourceTemplateDefinition orders;
    orders.uriTemplate = QStringLiteral("app://orders/{id}");
    ASSERT_TRUE(server.addResourceTemplate(
            orders,
            [](const QString &, const QHash<QString, QString> &) -> Expected<ResourceContents> {
                return failure(QStringLiteral("no such order"));
            }));
    LocalClient c(name);
    const QJsonObject r =
            c.request(QStringLiteral("resources/read"),
                      withMeta({ { QStringLiteral("uri"), QStringLiteral("app://orders/7") } }));
    EXPECT_EQ(errorCode(r), -32602); // as any missing resource (SEP-2164)
    EXPECT_EQ(r.value(QStringLiteral("error")).toObject().value(QStringLiteral("message")),
              QStringLiteral("Resource not found: no such order"));
    const QJsonObject list = c.request(QStringLiteral("resources/templates/list"), withMeta())
                                     .value(QStringLiteral("result"))
                                     .toObject();
    EXPECT_EQ(list.value(QStringLiteral("resourceTemplates")).toArray().size(), 1);
    EXPECT_EQ(list.value(QStringLiteral("ttlMs")).toInt(-1), 0);
}

TEST_F(ModernTest, AMissingResourceIsInvalidParams)
{
    LocalClient c(name);
    const QJsonObject r =
            c.request(QStringLiteral("resources/read"),
                      withMeta({ { QStringLiteral("uri"), QStringLiteral("app://nothing") } }));
    EXPECT_EQ(errorCode(r), -32602); // -32002 must not be sent
    EXPECT_EQ(r.value(QStringLiteral("error"))
                      .toObject()
                      .value(QStringLiteral("data"))
                      .toObject()
                      .value(QStringLiteral("uri"))
                      .toString(),
              QStringLiteral("app://nothing"));
}

TEST_F(ModernTest, RemovedMethodsAreNotFound)
{
    LocalClient c(name);
    for (const char *m :
         { "ping", "logging/setLevel", "resources/subscribe", "resources/unsubscribe" }) {
        EXPECT_EQ(errorCode(c.request(QString::fromLatin1(m), withMeta())), -32601) << m;
    }
}

TEST_F(ModernTest, ALegacyClientIsUnchanged)
{
    LocalClient c(name);
    const QJsonObject init = resultOf(c.initialize());
    EXPECT_FALSE(init.contains(QStringLiteral("resultType")));
    const QJsonObject list = resultOf(c.request(QStringLiteral("tools/list")));
    EXPECT_FALSE(list.contains(QStringLiteral("resultType")));
    EXPECT_TRUE(c.request(QStringLiteral("ping")).contains(QStringLiteral("result")));
    // A 2026-07-28 client probing first, then falling back, still gets the handshake.
    LocalClient dual(name);
    EXPECT_TRUE(dual.request(QStringLiteral("server/discover"), withMeta())
                        .contains(QStringLiteral("result")));
}

TEST_F(ModernTest, DiscoverIsAnsweredBeforeApprovalAndOtherRequestsWait)
{
    collectRequests();
    LocalClient c(name);
    EXPECT_TRUE(c.request(QStringLiteral("server/discover"), withMeta())
                        .contains(QStringLiteral("result")));
    EXPECT_TRUE(requests.isEmpty()); // discover alone asks nothing

    const int list = c.sendRequest(QStringLiteral("tools/list"), withMeta());
    ASSERT_TRUE(waitUntil([&] { return requests.size() == 1; }));
    const int call =
            c.sendRequest(QStringLiteral("tools/call"),
                          withMeta({ { QStringLiteral("name"), QStringLiteral("echo") } }));
    const SessionRequest request = requests.constFirst();
    EXPECT_EQ(request.clientName(), QStringLiteral("modern-gtest"));
    // Still waiting: a request answered at once comes back first.
    EXPECT_TRUE(c.request(QStringLiteral("server/discover"), withMeta())
                        .contains(QStringLiteral("result")));
    EXPECT_EQ(c.waitForResponse(list, 0), QJsonObject());

    request.approve();
    EXPECT_TRUE(resultOf(c.waitForResponse(list)).contains(QStringLiteral("tools")));
    EXPECT_TRUE(resultOf(c.waitForResponse(call)).contains(QStringLiteral("content")));
    EXPECT_EQ(requests.size(), 1); // asked once per connection
}

TEST_F(ModernTest, ARefusalFailsTheWaitingRequestsAndCloses)
{
    collectRequests();
    LocalClient c(name);
    const int first = c.sendRequest(QStringLiteral("tools/list"), withMeta());
    ASSERT_TRUE(waitUntil([&] { return requests.size() == 1; }));
    const int second = c.sendRequest(QStringLiteral("resources/list"), withMeta());
    // Both are queued before the answer: a round trip on the same socket says so.
    EXPECT_TRUE(c.request(QStringLiteral("server/discover"), withMeta())
                        .contains(QStringLiteral("result")));

    requests.constFirst().deny(QStringLiteral("not today"));
    for (const int id : { first, second }) {
        const QJsonObject r = c.waitForResponse(id);
        EXPECT_EQ(errorCode(r), -31001);
        EXPECT_EQ(r.value(QStringLiteral("error"))
                          .toObject()
                          .value(QStringLiteral("message"))
                          .toString(),
                  QStringLiteral("not today"));
    }
    EXPECT_TRUE(waitUntil([&] { return c.socket().state() == QLocalSocket::UnconnectedState; }));
}

TEST_F(ModernTest, NoLogNotificationsGoToAModernClient)
{
    LocalClient legacy(name);
    legacy.initialize();
    legacy.request(QStringLiteral("logging/setLevel"),
                   { { QStringLiteral("level"), QStringLiteral("debug") } });
    LocalClient modern(name);
    ASSERT_TRUE(modern.request(QStringLiteral("tools/list"), withMeta())
                        .contains(QStringLiteral("result")));

    server.sendLogMessage(LogLevel::Error, QStringLiteral("test"), QStringLiteral("boom"));
    EXPECT_TRUE(legacy.waitForNotification(QStringLiteral("notifications/message")));
    // The modern client's next answer comes after anything sent before it.
    modern.request(QStringLiteral("tools/list"), withMeta());
    EXPECT_TRUE(modern.notifications().isEmpty());
}

TEST_F(ModernTest, AListenCarriesOnlyWhatItAskedFor)
{
    LocalClient c(name);
    const int listen = c.sendRequest(
            QStringLiteral("subscriptions/listen"),
            withMeta({ { QStringLiteral("notifications"),
                         QJsonObject{ { QStringLiteral("toolsListChanged"), true },
                                      { QStringLiteral("promptsListChanged"), true },
                                      { QStringLiteral("resourceSubscriptions"),
                                        QJsonArray{ QStringLiteral("app://state") } } } } }));
    ASSERT_TRUE(c.waitForNotification(QStringLiteral("notifications/subscriptions/acknowledged")));
    // A resources/updated for the subscription may follow it at once.
    const QJsonObject ack =
            c.notificationParams(QStringLiteral("notifications/subscriptions/acknowledged"));
    EXPECT_EQ(ack.value(QStringLiteral("_meta")).toObject().value(kSubscriptionId).toInt(), listen);
    const QJsonObject agreed = ack.value(QStringLiteral("notifications")).toObject();
    EXPECT_TRUE(agreed.value(QStringLiteral("toolsListChanged")).toBool());
    EXPECT_FALSE(agreed.contains(QStringLiteral("promptsListChanged"))); // Sonde has none
    EXPECT_FALSE(agreed.contains(QStringLiteral("resourcesListChanged"))); // not asked

    qsizetype from = c.notifications().size();
    ToolDefinition def;
    def.name = QStringLiteral("more");
    server.addTool(def, [](const QJsonObject &) { return ToolResult::text("more"); });
    ASSERT_TRUE(
            c.waitForNotification(QStringLiteral("notifications/tools/list_changed"), 3000, from));
    EXPECT_EQ(c.notificationParams(QStringLiteral("notifications/tools/list_changed"), from)
                      .value(QStringLiteral("_meta"))
                      .toObject()
                      .value(kSubscriptionId)
                      .toInt(),
              listen);

    from = c.notifications().size();
    server.notifyResourceUpdated(QStringLiteral("app://state"));
    ASSERT_TRUE(
            c.waitForNotification(QStringLiteral("notifications/resources/updated"), 3000, from));
    const QJsonObject updated =
            c.notificationParams(QStringLiteral("notifications/resources/updated"), from);
    EXPECT_EQ(updated.value(QStringLiteral("uri")).toString(), QStringLiteral("app://state"));
    EXPECT_EQ(updated.value(QStringLiteral("_meta")).toObject().value(kSubscriptionId).toInt(),
              listen);

    // A resource list change wasn't asked for: nothing, as a round trip after it shows.
    from = c.notifications().size();
    ResourceDefinition res;
    res.uri = QStringLiteral("app://other");
    server.addResource(res, [](const QString &) {
        return ResourceContents::fromText(QStringLiteral("x"), QString());
    });
    server.removeTool(QStringLiteral("more")); // a change that is sent, with the other
    ASSERT_TRUE(
            c.waitForNotification(QStringLiteral("notifications/tools/list_changed"), 3000, from));
    // Both changes are sent together; anything sent comes before this answer.
    ASSERT_TRUE(
            c.request(QStringLiteral("tools/list"), withMeta()).contains(QStringLiteral("result")));
    for (qsizetype i = from; i < c.notifications().size(); ++i) {
        EXPECT_NE(c.notifications().at(i).value(QStringLiteral("method")).toString(),
                  QStringLiteral("notifications/resources/list_changed"));
    }
}

TEST_F(ModernTest, ListensHaveALimit)
{
    // Each is held open and gets every change: bounded as event streams are (design 0074).
    ServerLimits l = server.limits();
    l.maxConcurrentToolCalls = 2;
    server.setLimits(l);
    LocalClient c(name);
    const QJsonObject tools{ { QStringLiteral("notifications"),
                               QJsonObject{ { QStringLiteral("toolsListChanged"), true } } } };
    const int first = c.sendRequest(QStringLiteral("subscriptions/listen"), withMeta(tools));
    c.sendRequest(QStringLiteral("subscriptions/listen"), withMeta(tools));
    const QJsonObject third = c.request(QStringLiteral("subscriptions/listen"), withMeta(tools))
                                      .value(QStringLiteral("error"))
                                      .toObject();
    EXPECT_EQ(third.value(QStringLiteral("code")).toInt(), -32025);
    EXPECT_EQ(third.value(QStringLiteral("data")).toObject(),
              (QJsonObject{ { QStringLiteral("limit"), QStringLiteral("subscriptions") },
                            { QStringLiteral("max"), 2 } }));
    // Ending one makes room.
    c.notify(QStringLiteral("notifications/cancelled"), { { QStringLiteral("requestId"), first } });
    c.sendRequest(QStringLiteral("subscriptions/listen"), withMeta(tools));
    ASSERT_TRUE(
            c.request(QStringLiteral("tools/list"), withMeta()).contains(QStringLiteral("result")));
    // The first two, and the one after the cancellation, were acknowledged.
    const QList<QJsonObject> sent = c.notifications();
    EXPECT_EQ(std::count_if(sent.cbegin(), sent.cend(),
                            [](const QJsonObject &n) {
                                return n.value(QStringLiteral("method")).toString()
                                        == QLatin1StringView(
                                                "notifications/subscriptions/acknowledged");
                            }),
              3);
}

TEST_F(ModernTest, ACancelledListenGetsNoAnswerAndNoMoreNotifications)
{
    LocalClient c(name);
    const QJsonObject tools{ { QStringLiteral("notifications"),
                               QJsonObject{ { QStringLiteral("toolsListChanged"), true } } } };
    const int cancelled = c.sendRequest(QStringLiteral("subscriptions/listen"), withMeta(tools));
    const int kept = c.sendRequest(QStringLiteral("subscriptions/listen"), withMeta(tools));
    c.notify(QStringLiteral("notifications/cancelled"),
             { { QStringLiteral("requestId"), cancelled } });
    // Both acknowledgements, and anything the cancellation sends, come before this answer.
    ASSERT_TRUE(
            c.request(QStringLiteral("tools/list"), withMeta()).contains(QStringLiteral("result")));
    const qsizetype from = c.notifications().size();

    ToolDefinition def;
    def.name = QStringLiteral("more");
    server.addTool(def, [](const QJsonObject &) { return ToolResult::text("more"); });
    // The kept listen's notification, and any for the cancelled one sent with it, come
    // before the answer that follows it.
    ASSERT_TRUE(
            c.waitForNotification(QStringLiteral("notifications/tools/list_changed"), 3000, from));
    ASSERT_TRUE(
            c.request(QStringLiteral("tools/list"), withMeta()).contains(QStringLiteral("result")));
    EXPECT_EQ(c.waitForResponse(cancelled, 0), QJsonObject());
    int changes = 0;
    for (qsizetype i = from; i < c.notifications().size(); ++i) {
        const QJsonObject n = c.notifications().at(i);
        if (n.value(QStringLiteral("method")).toString()
            != QLatin1StringView("notifications/tools/list_changed"))
            continue;
        ++changes;
        EXPECT_EQ(n.value(QStringLiteral("params"))
                          .toObject()
                          .value(QStringLiteral("_meta"))
                          .toObject()
                          .value(kSubscriptionId)
                          .toInt(),
                  kept);
    }
    EXPECT_EQ(changes, 1);
}

TEST_F(ModernTest, TheServerEndsAListenWithAResultAndACancellation)
{
    LocalClient c(name);
    const int listen = c.sendRequest(
            QStringLiteral("subscriptions/listen"),
            withMeta({ { QStringLiteral("notifications"),
                         QJsonObject{ { QStringLiteral("toolsListChanged"), true } } } }));
    ASSERT_TRUE(c.waitForNotification(QStringLiteral("notifications/subscriptions/acknowledged")));
    const qsizetype from = c.notifications().size();
    ASSERT_EQ(server.sessions().size(), 1);
    EXPECT_TRUE(server.endSession(server.sessions().constFirst().id));

    const QJsonObject done = resultOf(c.waitForResponse(listen));
    EXPECT_EQ(done.value(QStringLiteral("resultType")).toString(), QStringLiteral("complete"));
    EXPECT_EQ(done.value(QStringLiteral("_meta")).toObject().value(kSubscriptionId).toInt(),
              listen);
    ASSERT_TRUE(c.waitForNotification(QStringLiteral("notifications/cancelled"), 3000, from));
    EXPECT_EQ(c.notificationParams(QStringLiteral("notifications/cancelled"), from)
                      .value(QStringLiteral("requestId"))
                      .toInt(),
              listen);
}

TEST_F(ModernTest, ClosingTheServerEndsItsListens)
{
    LocalClient c(name);
    const int listen = c.sendRequest(
            QStringLiteral("subscriptions/listen"),
            withMeta({ { QStringLiteral("notifications"),
                         QJsonObject{ { QStringLiteral("toolsListChanged"), true } } } }));
    ASSERT_TRUE(c.waitForNotification(QStringLiteral("notifications/subscriptions/acknowledged")));
    const qsizetype from = c.notifications().size();

    server.close(); // as the application quits: the connection goes with it
    EXPECT_EQ(resultOf(c.waitForResponse(listen))
                      .value(QStringLiteral("_meta"))
                      .toObject()
                      .value(kSubscriptionId)
                      .toInt(),
              listen);
    EXPECT_TRUE(c.waitForNotification(QStringLiteral("notifications/cancelled"), 3000, from));
}
