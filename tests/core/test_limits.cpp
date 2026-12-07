// ServerLimits: sessions, connections, request size and time, concurrent calls, idle sessions.

#include <sonde/server.h>

#include "testsupport.h"

#include <QtCore/QJsonDocument>
#include <QtCore/QRegularExpression>

#include <gtest/gtest.h>

using namespace Sonde;
using namespace SondeTest;

namespace {

/// @brief A server with small limits, an HTTP listener, a local listener and a tool that never finishes on its own.
class LimitsTest : public ::testing::Test
{
protected:
    /// @brief Applies the limits from limits() before listening, so the transports pick them up.
    void SetUp() override
    {
        server.setLimits(limits());
        ASSERT_TRUE(server.listenHttp());
        port = server.httpPort();
        name = uniqueName(QStringLiteral("limits"));
        ASSERT_TRUE(server.listenLocal(name));
        ToolDefinition def;
        def.name = QStringLiteral("hold");
        server.addAsyncTool(def, [this](const ToolCall &call) { held << call; });
    }

    /// @brief The limits under test.
    virtual ServerLimits limits() const
    {
        ServerLimits l;
        l.maxSessions = 2;
        l.maxHttpConnections = 3;
        l.maxRequestBytes = 1024;
        l.requestTimeout = std::chrono::milliseconds(300);
        l.maxConcurrentToolCalls = 2;
        l.sessionIdleTimeout = std::chrono::milliseconds(200);
        return l;
    }

    /// @brief An initialize request body.
    static QByteArray initializeBody()
    {
        return R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-06-18"}})";
    }

    Server server; ///< Server under test.
    quint16 port = 0; ///< HTTP port.
    QString name; ///< Local socket name.
    QList<ToolCall> held; ///< Calls to the "hold" tool, unfinished.
};

/// @brief Opens a TCP connection to @p port and waits until it is connected.
std::unique_ptr<QTcpSocket> openConnection(quint16 port)
{
    auto socket = std::make_unique<QTcpSocket>();
    socket->connectToHost(QStringLiteral("127.0.0.1"), port);
    waitUntil([&] { return socket->state() == QAbstractSocket::ConnectedState; });
    return socket;
}

} // namespace

TEST_F(LimitsTest, LimitsCanBeReadBack)
{
    EXPECT_EQ(server.limits().maxSessions, 2);
    EXPECT_EQ(server.limits().maxConcurrentToolCalls, 2);
    const ServerLimits defaults;
    EXPECT_EQ(defaults.maxSessions, 32);
    EXPECT_EQ(defaults.maxRequestBytes, 4 * 1024 * 1024);
}

TEST_F(LimitsTest, SessionLimitAppliesAcrossTransports)
{
    EXPECT_EQ(http(port, "POST", "/mcp", { }, initializeBody()).status, 200);
    const LocalClient local(name);
    ASSERT_TRUE(waitUntil([&] { return server.sessionCount() == 2; }));

    const HttpResponse refused = http(port, "POST", "/mcp", { }, initializeBody());
    EXPECT_EQ(refused.status, 503);
    EXPECT_TRUE(refused.body.contains("Too many sessions"));

    // A further local connection is told why, then closed.
    LocalClient extra(name);
    EXPECT_TRUE(waitUntil([&] { return !extra.isConnected(); }));
    EXPECT_EQ(server.sessionCount(), 2);
}

TEST_F(LimitsTest, ConnectionLimit)
{
    std::vector<std::unique_ptr<QTcpSocket>> open;
    open.reserve(3);
    for (int i = 0; i < 3; ++i)
        open.push_back(openConnection(port));
    spin(50);
    const HttpResponse refused = http(port, "GET", "/mcp");
    EXPECT_EQ(refused.status, 503);
    EXPECT_TRUE(refused.body.contains("Too many connections"));
    open.clear(); // closing frees the slots
    EXPECT_TRUE(waitUntil(
            [&] { return http(port, "POST", "/mcp", { }, initializeBody()).status == 200; }));
}

TEST_F(LimitsTest, SlowAndIdleConnectionsAreClosed)
{
    // A request that never finishes arriving gets 408.
    const auto slow = openConnection(port);
    QByteArray received;
    QObject::connect(slow.get(), &QTcpSocket::readyRead, [&] { received += slow->readAll(); });
    slow->write("POST /mcp HTTP/1.1\r\nContent-Length: 50\r\n\r\n{\"partial\":");
    EXPECT_TRUE(waitUntil([&] { return received.startsWith("HTTP/1.1 408"); }, 3000));

    // An idle keep-alive connection is closed.
    const auto idle = openConnection(port);
    EXPECT_TRUE(
            waitUntil([&] { return idle->state() == QAbstractSocket::UnconnectedState; }, 3000));
}

TEST_F(LimitsTest, RequestSizeLimit)
{
    const QByteArray big(2000, 'x');
    EXPECT_EQ(http(port, "POST", "/mcp", { }, big).status, 413);

    LocalClient c(name);
    ASSERT_TRUE(c.isConnected());
    c.sendRaw(QByteArray(1500, 'x')); // no newline: a line longer than the limit
    EXPECT_TRUE(waitUntil([&] { return !c.isConnected(); }));
}

TEST_F(LimitsTest, AWholeLineOverTheLimitClosesTheLocalConnection)
{
    // With its newline, so it can arrive complete in one read: still over the limit.
    LocalClient c(name);
    ASSERT_TRUE(c.isConnected());
    c.sendRaw(QByteArray(1500, 'x') + '\n');
    EXPECT_TRUE(waitUntil([&] { return !c.isConnected(); }));
}

TEST_F(LimitsTest, AnIdStillInProgressIsRefused)
{
    LocalClient c(name);
    c.initialize();
    const QByteArray call =
            R"({"jsonrpc":"2.0","id":77,"method":"tools/call","params":{"name":"hold"}})"
            "\n";
    c.sendRaw(call);
    ASSERT_TRUE(waitUntil([&] { return held.size() == 1; }));
    c.sendRaw(call);
    const QJsonObject refused = c.waitForResponse(77);
    EXPECT_TRUE(refused.value(QStringLiteral("error"))
                        .toObject()
                        .value(QStringLiteral("message"))
                        .toString()
                        .contains(QStringLiteral("still in progress")))
            << QJsonDocument(refused).toJson().toStdString();
    EXPECT_EQ(held.size(), 1);
    // The first call is still the one in progress: it answers, and its id is free again.
    held.first().finish(ToolResult::text(QStringLiteral("done")));
    EXPECT_EQ(resultText(c.waitForResponse(77).value(QStringLiteral("result")).toObject()),
              QStringLiteral("done"));
}

TEST_F(LimitsTest, HttpCantEndALocalSession)
{
    LocalClient c(name);
    c.initialize();
    ASSERT_TRUE(waitUntil([&] { return server.sessions().size() == 1; }));
    const QByteArray id = server.sessions().constFirst().id.toLatin1();
    EXPECT_EQ(http(port, "DELETE", "/mcp", { { "Mcp-Session-Id", id } }).status, 404);
    EXPECT_EQ(server.sessionCount(), 1);
    EXPECT_TRUE(c.isConnected());
}

TEST_F(LimitsTest, ConcurrentToolCallLimit)
{
    LocalClient c(name);
    c.initialize();
    const int first = c.sendRequest(QStringLiteral("tools/call"),
                                    { { QStringLiteral("name"), QStringLiteral("hold") } });
    c.sendRequest(QStringLiteral("tools/call"),
                  { { QStringLiteral("name"), QStringLiteral("hold") } });
    ASSERT_TRUE(waitUntil([&] { return held.size() == 2; }));
    const QJsonObject third = c.callTool(QStringLiteral("hold"));
    EXPECT_TRUE(third.value(QStringLiteral("isError")).toBool());
    EXPECT_TRUE(resultText(third).contains(QStringLiteral("Too many tool calls")));

    held.first().finish(ToolResult::text(QStringLiteral("done")));
    // The slot is freed when the reply is sent; in WorkerThread mode that is
    // posted to the worker, so wait for the reply before the next call.
    ASSERT_FALSE(c.waitForResponse(first).isEmpty());
    c.sendRequest(QStringLiteral("tools/call"),
                  { { QStringLiteral("name"), QStringLiteral("hold") } });
    EXPECT_TRUE(waitUntil([&] { return held.size() == 3; })); // a slot was free again
}

TEST_F(LimitsTest, IdleHttpSessionsExpire)
{
    HttpClient c(port);
    c.initialize();
    ASSERT_EQ(server.sessionCount(), 1);
    EXPECT_TRUE(waitUntil([&] { return server.sessionCount() == 0; }, 3000));
    EXPECT_EQ(c.post(QJsonObject{ { QStringLiteral("jsonrpc"), QStringLiteral("2.0") },
                                  { QStringLiteral("id"), 2 },
                                  { QStringLiteral("method"), QStringLiteral("ping") } })
                      .status,
              404);
}

TEST_F(LimitsTest, LongCallKeepsItsKeepAliveConnection)
{
    // The idle timer counts from the response, not the request (finishPost restarts it),
    // so a call longer than requestTimeout keeps its connection.
    const auto socket = openConnection(port);
    QByteArray got;
    QObject::connect(socket.get(), &QTcpSocket::readyRead, [&] { got += socket->readAll(); });
    const auto post = [&](const QByteArray &body, const QByteArray &session) {
        QByteArray head =
                "POST /mcp HTTP/1.1\r\nHost: localhost\r\nContent-Type: application/json\r\n"
                "Accept: application/json, text/event-stream\r\n";
        if (!session.isEmpty())
            head += "Mcp-Session-Id: " + session + "\r\n";
        socket->write(head + "Content-Length: " + QByteArray::number(body.size()) + "\r\n\r\n"
                      + body);
    };
    post(initializeBody(), { });
    ASSERT_TRUE(waitUntil([&] { return got.contains("\"result\""); }));
    const QRegularExpression sessionHeader(QStringLiteral("Mcp-Session-Id: (\\S+)"),
                                           QRegularExpression::CaseInsensitiveOption);
    const QByteArray session = sessionHeader.match(QString::fromLatin1(got)).captured(1).toLatin1();
    ASSERT_FALSE(session.isEmpty()) << got.toStdString();

    got.clear();
    post(R"({"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"hold"}})", session);
    ASSERT_TRUE(waitUntil([&] { return held.size() == 1; }));
    spin(500); // longer than requestTimeout (300 ms)
    QElapsedTimer sinceFinished; // started before the response is written
    sinceFinished.start();
    held.first().finish(ToolResult::text(QStringLiteral("done")));
    ASSERT_TRUE(waitUntil([&] { return got.contains("done"); }));
    // Counted from the request, the idle connection would close at the next sweep (every
    // 250 ms); counted from the response, not before requestTimeout has passed since it.
    ASSERT_TRUE(waitUntil([&] { return socket->state() == QAbstractSocket::UnconnectedState; }));
    EXPECT_GE(sinceFinished.elapsed(), 300);
}
