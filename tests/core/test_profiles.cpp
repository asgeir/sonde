// Tool profiles (design 0081): what a listener's sessions may do, what they are told, and
// how the approval narrows it.

#include <sonde/server.h>

#include "server_p.h"
#include "testsupport.h"

#include <QtCore/QJsonArray>

#include <gtest/gtest.h>

using namespace Sonde;
using namespace SondeTest;

namespace {

/// @brief A server with a tool of each profile, and a full and a monitor local listener.
class ProfilesTest : public ::testing::Test
{
protected:
    /// @brief Adds the tools and starts the two listeners.
    void SetUp() override
    {
        ToolDefinition watch; // monitor, by saying so
        watch.name = QStringLiteral("watch_it");
        watch.profile = ToolProfile::Monitor;
        watch.annotations = QJsonObject{ { QStringLiteral("readOnlyHint"), true } };
        server.addAsyncTool(watch, [this](const ToolCall &call) {
            profiles << call.profile();
            call.finish(ToolResult::text(QStringLiteral("watched")));
        });
        ToolDefinition look; // observe, from its readOnlyHint
        look.name = QStringLiteral("look_at_it");
        look.annotations = QJsonObject{ { QStringLiteral("readOnlyHint"), true } };
        server.addTool(look, [](const QJsonObject &) { return ToolResult::text("looked"); });
        ToolDefinition change; // full: it says nothing
        change.name = QStringLiteral("change_it");
        server.addTool(change, [](const QJsonObject &) { return ToolResult::text("changed"); });

        fullName = uniqueName(QStringLiteral("profiles-full"));
        monitorName = uniqueName(QStringLiteral("profiles-monitor"));
        ASSERT_TRUE(server.listenLocal(fullName));
        ASSERT_TRUE(server.listenLocal(monitorName, ToolProfile::Monitor));
    }

    /// @brief The names in a tools/list response.
    static QStringList toolNames(const QJsonObject &response)
    {
        QStringList names;
        const QJsonArray tools = response.value(QStringLiteral("result"))
                                         .toObject()
                                         .value(QStringLiteral("tools"))
                                         .toArray();
        for (const auto &t : tools)
            names << t.toObject().value(QStringLiteral("name")).toString();
        names.sort();
        return names;
    }

    /// @brief The first text of a tool's result.
    static QString text(const QJsonObject &result)
    {
        return result.value(QStringLiteral("content"))
                .toArray()
                .first()
                .toObject()
                .value(QStringLiteral("text"))
                .toString();
    }

    /// @brief Whether a tool's result is a tool error.
    static bool isError(const QJsonObject &result)
    {
        return result.value(QStringLiteral("isError")).toBool();
    }

    /// @brief The instructions in an initialize response.
    static QString instructions(const QJsonObject &response)
    {
        return response.value(QStringLiteral("result"))
                .toObject()
                .value(QStringLiteral("instructions"))
                .toString();
    }

    Server server; ///< The server under test.
    QString fullName; ///< Its full listener's socket name.
    QString monitorName; ///< Its monitor listener's.
    QList<ToolProfile> profiles; ///< What watch_it's calls said their profile was.
};

} // namespace

TEST_F(ProfilesTest, EachListenerListsItsProfilesTools)
{
    EXPECT_EQ(server.localServerName(ToolProfile::Monitor).isEmpty(), false);
    EXPECT_FALSE(server.isListeningLocal(ToolProfile::Observe));

    LocalClient full(fullName);
    full.initialize();
    EXPECT_EQ(toolNames(full.request(QStringLiteral("tools/list"))),
              QStringList({ QStringLiteral("change_it"), QStringLiteral("look_at_it"),
                            QStringLiteral("watch_it") }));

    LocalClient monitor(monitorName);
    monitor.initialize();
    EXPECT_EQ(toolNames(monitor.request(QStringLiteral("tools/list"))),
              QStringList({ QStringLiteral("watch_it") }));

    ASSERT_TRUE(server.listenLocal(uniqueName(QStringLiteral("profiles-observe")),
                                   ToolProfile::Observe));
    LocalClient observe(server.localServerName(ToolProfile::Observe));
    observe.initialize();
    EXPECT_EQ(toolNames(observe.request(QStringLiteral("tools/list"))),
              QStringList({ QStringLiteral("look_at_it"), QStringLiteral("watch_it") }));
}

TEST_F(ProfilesTest, AToolTheProfileDoesntListIsRefusedWithWhy)
{
    LocalClient monitor(monitorName);
    monitor.initialize();
    const QJsonObject refused = monitor.callTool(QStringLiteral("change_it"));
    EXPECT_TRUE(isError(refused));
    EXPECT_EQ(text(refused),
              QStringLiteral("change_it isn't available: this endpoint is for monitoring."));
    EXPECT_EQ(text(monitor.callTool(QStringLiteral("watch_it"))), QStringLiteral("watched"));
    // A tool that doesn't exist at all fails as it always did.
    EXPECT_TRUE(monitor.callTool(QStringLiteral("no_such_tool")).isEmpty()); // a JSON-RPC error

    LocalClient full(fullName);
    full.initialize();
    EXPECT_EQ(text(full.callTool(QStringLiteral("change_it"))), QStringLiteral("changed"));
    EXPECT_EQ(text(full.callTool(QStringLiteral("watch_it"))), QStringLiteral("watched"));
    EXPECT_EQ(profiles, QList({ ToolProfile::Monitor, ToolProfile::Full }));
}

TEST_F(ProfilesTest, InstructionsBelowFullSayItOnlyReadsAndKeepTheirOwnParagraphs)
{
    server.appendInstructions(QStringLiteral("For everyone."));
    ServerPrivate::get(&server)->appendInstructions(QStringLiteral("For acting."),
                                                    ToolProfile::Full);
    LocalClient full(fullName);
    EXPECT_EQ(instructions(full.initialize()), QStringLiteral("For everyone.\n\nFor acting."));
    LocalClient monitor(monitorName);
    EXPECT_EQ(instructions(monitor.initialize()),
              QStringLiteral("This endpoint is for monitoring: it reads the application and "
                             "never changes it.\n\nFor everyone."));
    EXPECT_EQ(server.instructions(), QStringLiteral("For everyone.\n\nFor acting."));
}

TEST_F(ProfilesTest, TheApprovalCanLowerAProfileButNotRaiseIt)
{
    QList<SessionRequest> requests;
    server.setSessionApproval([&](const SessionRequest &r) { requests << r; });
    server.appendInstructions(QStringLiteral("For everyone."));

    LocalClient full(fullName);
    const int fullInit = full.sendRequest(
            QStringLiteral("initialize"),
            { { QStringLiteral("protocolVersion"), QStringLiteral("2025-06-18") } });
    ASSERT_TRUE(waitUntil([&] { return requests.size() == 1; }));
    EXPECT_EQ(requests.constFirst().profile(), ToolProfile::Full);
    requests.constFirst().approve(ToolProfile::Observe);
    // Told as an observe session is, though it came to the full listener.
    EXPECT_TRUE(instructions(full.waitForResponse(fullInit))
                        .startsWith(QStringLiteral("This endpoint is for monitoring")));
    EXPECT_EQ(toolNames(full.request(QStringLiteral("tools/list"))),
              QStringList({ QStringLiteral("look_at_it"), QStringLiteral("watch_it") }));
    EXPECT_TRUE(isError(full.callTool(QStringLiteral("change_it"))));

    LocalClient monitor(monitorName);
    const int monitorInit = monitor.sendRequest(
            QStringLiteral("initialize"),
            { { QStringLiteral("protocolVersion"), QStringLiteral("2025-06-18") } });
    ASSERT_TRUE(waitUntil([&] { return requests.size() == 2; }));
    EXPECT_EQ(requests.at(1).profile(), ToolProfile::Monitor);
    requests.at(1).approve(ToolProfile::Full);
    EXPECT_TRUE(monitor.waitForResponse(monitorInit).contains(QStringLiteral("result")));
    EXPECT_EQ(toolNames(monitor.request(QStringLiteral("tools/list"))),
              QStringList({ QStringLiteral("watch_it") }));

    QList<ToolProfile> listed;
    for (const SessionInfo &s : server.sessions())
        listed << s.profile;
    EXPECT_EQ(listed, QList({ ToolProfile::Observe, ToolProfile::Monitor }));
}

TEST(ProfilesHttp, EachListenerHasItsOwnTokenAndSessions)
{
    Server server;
    ToolDefinition change;
    change.name = QStringLiteral("change_it");
    server.addTool(change, [](const QJsonObject &) { return ToolResult::text("changed"); });
    server.setHttpAuthToken(QStringLiteral("full-token"));
    ASSERT_TRUE(server.listenHttp(QHostAddress::LocalHost, 0));
    ASSERT_TRUE(server.listenHttp(QHostAddress::LocalHost, 0, ToolProfile::Monitor));
    const quint16 fullPort = server.httpPort();
    const quint16 monitorPort = server.httpPort(ToolProfile::Monitor);
    ASSERT_NE(fullPort, monitorPort);
    EXPECT_EQ(server.httpUrl(ToolProfile::Monitor).port(), monitorPort);

    // Without a token of its own, the monitor listener takes the full one.
    const auto status = [](quint16 port, const QByteArray &token) {
        return http(port, "POST", "/mcp", { { "Authorization", "Bearer " + token } }, "{}").status;
    };
    EXPECT_EQ(status(monitorPort, "full-token"), 400);
    // With one, only its own: a monitoring client never holds the full token.
    server.setHttpAuthToken(QStringLiteral("monitor-token"), ToolProfile::Monitor);
    EXPECT_EQ(status(monitorPort, "full-token"), 401);
    EXPECT_EQ(status(monitorPort, "monitor-token"), 400);
    EXPECT_EQ(status(fullPort, "monitor-token"), 401);
    // Changing the full token leaves the monitor listener's own.
    server.setHttpAuthToken(QStringLiteral("full-token-2"));
    EXPECT_EQ(status(monitorPort, "monitor-token"), 400);
    EXPECT_EQ(status(fullPort, "full-token-2"), 400);
}

TEST(ProfilesHttp, ASessionIsAnsweredOnlyByItsOwnListener)
{
    Server server;
    ToolDefinition change;
    change.name = QStringLiteral("change_it");
    server.addTool(change, [](const QJsonObject &) { return ToolResult::text("changed"); });
    ASSERT_TRUE(server.listenHttp(QHostAddress::LocalHost, 0));
    ASSERT_TRUE(server.listenHttp(QHostAddress::LocalHost, 0, ToolProfile::Monitor));

    // A monitoring client that learns a full session's id can't use it on its own port.
    HttpClient full(server.httpPort());
    full.initialize();
    const QJsonObject call{ { QStringLiteral("jsonrpc"), QStringLiteral("2.0") },
                            { QStringLiteral("id"), 7 },
                            { QStringLiteral("method"), QStringLiteral("tools/call") },
                            { QStringLiteral("params"),
                              QJsonObject{
                                      { QStringLiteral("name"), QStringLiteral("change_it") } } } };
    const HttpResponse borrowed = http(server.httpPort(ToolProfile::Monitor), "POST", "/mcp",
                                       { { "Content-Type", "application/json" },
                                         { "Accept", "application/json, text/event-stream" },
                                         { "Mcp-Session-Id", full.sessionId() } },
                                       QJsonDocument(call).toJson(QJsonDocument::Compact));
    EXPECT_EQ(borrowed.status, 404);
}

TEST(ProfilesEnvironment, SondeProfileSetsTheListenersProfile)
{
    const QString name = uniqueName(QStringLiteral("profiles-env"));
    qputenv("SONDE_LOCAL", name.toUtf8());
    qputenv("SONDE_PROFILE", "monitor");
    {
        Server server;
        EXPECT_TRUE(server.listenFromEnvironment());
        EXPECT_TRUE(server.isListeningLocal(ToolProfile::Monitor));
        EXPECT_FALSE(server.isListeningLocal());
    }
    // A name it doesn't know opens nothing, rather than more than was asked for.
    qputenv("SONDE_PROFILE", "monitr");
    {
        Server server;
        EXPECT_FALSE(server.listenFromEnvironment());
        EXPECT_FALSE(server.isListeningLocal());
    }
    qunsetenv("SONDE_PROFILE");
    qunsetenv("SONDE_LOCAL");
}

TEST(ProfileNames, RoundTrip)
{
    for (const ToolProfile p : { ToolProfile::Monitor, ToolProfile::Observe, ToolProfile::Full })
        EXPECT_EQ(toolProfileFromName(toolProfileName(p)), p);
    EXPECT_EQ(toolProfileFromName(u"OBSERVE"), ToolProfile::Observe);
    EXPECT_FALSE(toolProfileFromName(u"read-only").has_value());
}

TEST_F(ProfilesTest, AClientThatAsksIsToldEachToolsProfile)
{
    LocalClient full(fullName);
    full.initialize();
    const auto profilesIn = [](const QJsonObject &response) {
        QStringList named;
        const QJsonArray tools = response.value(QStringLiteral("result"))
                                         .toObject()
                                         .value(QStringLiteral("tools"))
                                         .toArray();
        for (const auto &t : tools) {
            const QJsonObject tool = t.toObject();
            named << tool.value(QStringLiteral("name")).toString() + QLatin1Char('=')
                            + tool.value(QStringLiteral("_meta"))
                                      .toObject()
                                      .value(QStringLiteral("sonde/profile"))
                                      .toString();
        }
        named.sort();
        return named;
    };
    // Not unasked: every session would pay for it.
    EXPECT_EQ(profilesIn(full.request(QStringLiteral("tools/list"))),
              QStringList({ QStringLiteral("change_it="), QStringLiteral("look_at_it="),
                            QStringLiteral("watch_it=") }));
    const QJsonObject asked{ { QStringLiteral("_meta"),
                               QJsonObject{ { QStringLiteral("sonde/profiles"), true } } } };
    EXPECT_EQ(profilesIn(full.request(QStringLiteral("tools/list"), asked)),
              QStringList({ QStringLiteral("change_it=full"), QStringLiteral("look_at_it=observe"),
                            QStringLiteral("watch_it=monitor") }));
}
