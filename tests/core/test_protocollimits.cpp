// Limits in the protocol layer (design 0074): cancelled calls, input and output held back,
// initialize as a notification, the idle timeout, and reads counted with tool calls.

#include <sonde/server.h>

#include "testsupport.h"

#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtNetwork/QLocalSocket>
#include <QtNetwork/QTcpSocket>

#include <gtest/gtest.h>

using namespace Sonde;
using namespace SondeTest;

namespace {

/// @brief A server with an HTTP and a local listener and a tool that never finishes on its own.
class ProtocolLimitsTest : public ::testing::Test
{
protected:
    /// @brief Sets the limits, listens on both transports, and adds the tool and a resource.
    void SetUp() override
    {
        ServerLimits l;
        l.maxConcurrentToolCalls = 4;
        server.setLimits(l);
        ASSERT_TRUE(server.listenHttp());
        port = server.httpPort();
        name = uniqueName(QStringLiteral("protocollimits"));
        ASSERT_TRUE(server.listenLocal(name));
        ToolDefinition def;
        def.name = QStringLiteral("hold");
        server.addAsyncTool(def, [this](const ToolCall &call) { held << call; });
        ResourceDefinition res;
        res.uri = QStringLiteral("test://thing");
        res.name = QStringLiteral("thing");
        server.addResource(res, [](const QString &) {
            return ResourceContents::fromText(QStringLiteral("it"));
        });
    }

    /// @brief Opens a raw connection to the HTTP port.
    std::unique_ptr<QTcpSocket> connectHttp() const
    {
        auto socket = std::make_unique<QTcpSocket>();
        socket->connectToHost(QStringLiteral("127.0.0.1"), port);
        EXPECT_TRUE(waitUntil([&] { return socket->state() == QAbstractSocket::ConnectedState; }));
        return socket;
    }

    /// @brief Writes a POST of @p body for @p session on @p socket, without waiting.
    static void post(QTcpSocket *socket, const QByteArray &session, const QByteArray &body)
    {
        socket->write("POST /mcp HTTP/1.1\r\nHost: localhost\r\nContent-Type: application/json\r\n"
                      "Accept: application/json, text/event-stream\r\nMcp-Session-Id: "
                      + session + "\r\nContent-Length: " + QByteArray::number(body.size())
                      + "\r\n\r\n" + body);
    }

    /// @brief A notifications/cancelled body for request @p id.
    static QJsonObject cancelled(int id)
    {
        return QJsonObject{ { QStringLiteral("jsonrpc"), QStringLiteral("2.0") },
                            { QStringLiteral("method"), QStringLiteral("notifications/cancelled") },
                            { QStringLiteral("params"),
                              QJsonObject{ { QStringLiteral("requestId"), id } } } };
    }

    /// @brief The JSON body of the HTTP response collected in @p received, once complete.
    static QByteArray bodyOf(const QByteArray &received)
    {
        const qsizetype end = received.indexOf("\r\n\r\n");
        return end < 0 ? QByteArray() : received.mid(end + 4);
    }

    Server server; ///< Server under test.
    quint16 port = 0; ///< HTTP port.
    QString name; ///< Local socket name.
    QList<ToolCall> held; ///< Calls to the "hold" tool, unfinished.
};

} // namespace

TEST_F(ProtocolLimitsTest, ACancelledCallInAPostIsAnsweredWithAnError)
{
    HttpClient client(port);
    client.initialize();
    const auto socket = connectHttp();
    QByteArray got;
    QObject::connect(socket.get(), &QTcpSocket::readyRead, [&] { got += socket->readAll(); });
    post(socket.get(), client.sessionId(),
         R"({"jsonrpc":"2.0","id":5,"method":"tools/call","params":{"name":"hold"}})");
    ASSERT_TRUE(waitUntil([&] { return held.size() == 1; }));

    EXPECT_EQ(client.post(cancelled(5)).status, 202);
    // Before design 0074 the POST was never answered, and its connection stayed busy.
    ASSERT_TRUE(waitUntil([&] { return got.contains("\"error\""); })) << got.toStdString();
    EXPECT_TRUE(got.startsWith("HTTP/1.1 200"));
    const QJsonObject error =
            QJsonDocument::fromJson(bodyOf(got)).object().value(QStringLiteral("error")).toObject();
    EXPECT_EQ(error.value(QStringLiteral("code")).toInt(), -31004);

    // The connection is free for the next request.
    got.clear();
    post(socket.get(), client.sessionId(), R"({"jsonrpc":"2.0","id":6,"method":"ping"})");
    EXPECT_TRUE(waitUntil([&] { return got.contains("\"id\":6"); })) << got.toStdString();
}

TEST_F(ProtocolLimitsTest, ACancelledMemberOfABatchIsLeftOutOverHttp)
{
    HttpClient client(port);
    client.initialize();
    const auto socket = connectHttp();
    QByteArray got;
    QObject::connect(socket.get(), &QTcpSocket::readyRead, [&] { got += socket->readAll(); });
    post(socket.get(), client.sessionId(),
         R"([{"jsonrpc":"2.0","id":7,"method":"tools/call","params":{"name":"hold"}},)"
         R"({"jsonrpc":"2.0","id":8,"method":"tools/call","params":{"name":"hold"}}])");
    ASSERT_TRUE(waitUntil([&] { return held.size() == 2; }));
    client.post(cancelled(7));
    const auto second = std::find_if(held.begin(), held.end(),
                                     [](const ToolCall &c) { return !c.isCancelled(); });
    ASSERT_NE(second, held.end());
    second->finish(ToolResult::text(QStringLiteral("done")));

    ASSERT_TRUE(waitUntil([&] { return got.contains("done"); })) << got.toStdString();
    const QJsonArray answers = QJsonDocument::fromJson(bodyOf(got)).array();
    ASSERT_EQ(answers.size(), 1) << got.toStdString();
    EXPECT_EQ(answers.at(0).toObject().value(QStringLiteral("id")).toInt(), 8);
}

TEST_F(ProtocolLimitsTest, ABatchWhoseCallsAreAllCancelledGets202)
{
    HttpClient client(port);
    client.initialize();
    const auto socket = connectHttp();
    QByteArray got;
    QObject::connect(socket.get(), &QTcpSocket::readyRead, [&] { got += socket->readAll(); });
    post(socket.get(), client.sessionId(),
         R"([{"jsonrpc":"2.0","id":9,"method":"tools/call","params":{"name":"hold"}}])");
    ASSERT_TRUE(waitUntil([&] { return held.size() == 1; }));
    client.post(cancelled(9));
    EXPECT_TRUE(waitUntil([&] { return got.startsWith("HTTP/1.1 202"); })) << got.toStdString();
}

TEST_F(ProtocolLimitsTest, ACancelledMemberOfABatchIsLeftOutOnTheLocalSocket)
{
    LocalClient c(name);
    c.initialize();
    c.sendRaw(R"([{"jsonrpc":"2.0","id":11,"method":"tools/call","params":{"name":"hold"}},)"
              R"({"jsonrpc":"2.0","id":12,"method":"tools/call","params":{"name":"hold"}}])"
              "\n");
    ASSERT_TRUE(waitUntil([&] { return held.size() == 2; }));
    c.notify(QStringLiteral("notifications/cancelled"),
             QJsonObject{ { QStringLiteral("requestId"), 11 } });
    ASSERT_TRUE(waitUntil([&] { return held.at(0).isCancelled() || held.at(1).isCancelled(); }));
    for (const ToolCall &call : held) {
        if (!call.isCancelled())
            call.finish(ToolResult::text(QStringLiteral("done")));
    }
    // Before design 0074 the batch was never answered.
    ASSERT_TRUE(waitUntil([&] { return c.batches().size() == 1; }));
    const QJsonArray answers = c.batches().constFirst();
    ASSERT_EQ(answers.size(), 1);
    EXPECT_EQ(answers.at(0).toObject().value(QStringLiteral("id")).toInt(), 12);
}

TEST_F(ProtocolLimitsTest, InitializeAsANotificationStartsNoSession)
{
    const HttpResponse r =
            http(port, "POST", "/mcp", { }, R"({"jsonrpc":"2.0","method":"initialize"})");
    EXPECT_EQ(r.status, 400);
    EXPECT_TRUE(r.body.contains("Mcp-Session-Id"));
    spin(20);
    EXPECT_EQ(server.sessionCount(), 0);
}

TEST_F(ProtocolLimitsTest, TheIdleTimeoutFollowsSetLimits)
{
    // Listening with the default (30 minutes) checked once a minute: lowering it later
    // took up to that long to have effect before design 0074.
    HttpClient client(port);
    client.initialize();
    ASSERT_EQ(server.sessionCount(), 1);
    ServerLimits l = server.limits();
    l.sessionIdleTimeout = std::chrono::milliseconds(100);
    server.setLimits(l);
    EXPECT_TRUE(waitUntil([&] { return server.sessionCount() == 0; }, 3000));
}

TEST(ProtocolLimits, AnIdleTimeoutOfZeroNeverExpires)
{
    // Set before listening, as an application would. Before design 0074, 0 ended every
    // session within the 50 ms check.
    Server server;
    ServerLimits l;
    l.sessionIdleTimeout = std::chrono::milliseconds(0);
    server.setLimits(l);
    ASSERT_TRUE(server.listenHttp());
    HttpClient client(server.httpPort());
    client.initialize();
    ASSERT_EQ(server.sessionCount(), 1);
    spin(300);
    EXPECT_EQ(server.sessionCount(), 1);
}

TEST_F(ProtocolLimitsTest, InputOnANotificationStreamClosesIt)
{
    HttpClient client(port);
    client.initialize();
    const auto socket = connectHttp();
    QByteArray got;
    QObject::connect(socket.get(), &QTcpSocket::readyRead, [&] { got += socket->readAll(); });
    socket->write("GET /mcp HTTP/1.1\r\nHost: localhost\r\nAccept: text/event-stream\r\n"
                  "Mcp-Session-Id: "
                  + client.sessionId() + "\r\n\r\n");
    ASSERT_TRUE(waitUntil([&] { return got.contains("stream open"); }));
    // Before design 0074 this was kept, without limit.
    socket->write("more bytes that can't belong to anything");
    EXPECT_TRUE(waitUntil([&] { return socket->state() == QAbstractSocket::UnconnectedState; }));
}

TEST_F(ProtocolLimitsTest, ResourceReadsCountWithToolCalls)
{
    LocalClient c(name);
    c.initialize();
    for (int i = 0; i < 4; ++i) {
        c.sendRequest(QStringLiteral("tools/call"),
                      { { QStringLiteral("name"), QStringLiteral("hold") } });
    }
    ASSERT_TRUE(waitUntil([&] { return held.size() == 4; }));
    const QJsonObject refused =
            c.request(QStringLiteral("resources/read"),
                      { { QStringLiteral("uri"), QStringLiteral("test://thing") } });
    EXPECT_TRUE(refused.value(QStringLiteral("error"))
                        .toObject()
                        .value(QStringLiteral("message"))
                        .toString()
                        .contains(QStringLiteral("Too many tool calls")))
            << QJsonDocument(refused).toJson().toStdString();

    held.first().finish(ToolResult::text(QStringLiteral("done")));
    EXPECT_TRUE(waitUntil([&] {
        return c.request(QStringLiteral("resources/read"),
                         { { QStringLiteral("uri"), QStringLiteral("test://thing") } })
                .contains(QStringLiteral("result"));
    }));
}

TEST_F(ProtocolLimitsTest, AClientThatDoesntReadLosesNotificationsAndIsToldSo)
{
    ServerLimits l = server.limits();
    l.maxPendingWriteBytes = 4096;
    server.setLimits(l);

    // A raw client, so the test decides when it reads.
    QLocalSocket socket;
    socket.connectToServer(name);
    ASSERT_TRUE(socket.waitForConnected(3000));
    QByteArray got;
    socket.write(
            R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-06-18"}})"
            "\n");
    ASSERT_TRUE(waitUntil([&] {
        got += socket.readAll();
        return got.contains("\"id\":1");
    }));
    socket.write(R"({"jsonrpc":"2.0","method":"notifications/initialized"})"
                 "\n");
    socket.flush();
    spin(20);

    // Stop reading: Qt keeps at most a byte, so the operating system's buffer fills, then
    // Sonde's own above the mark.
    socket.setReadBufferSize(1);
    constexpr int kSent = 4000;
    const QString filler(1000, QLatin1Char('x'));
    for (int i = 0; i < kSent; ++i)
        server.sendLogMessage(LogLevel::Warning, QStringLiteral("test"), filler);
    spin(200);

    // Read everything: the dropped notifications are reported once it drains.
    socket.setReadBufferSize(0);
    got.clear();
    ASSERT_TRUE(waitUntil(
            [&] {
                got += socket.readAll();
                return got.contains("notifications were dropped");
            },
            10000))
            << got.size() << " bytes read";
    spin(50);
    got += socket.readAll();
    EXPECT_LT(got.count("\"logger\":\"test\""), kSent);
}

TEST_F(ProtocolLimitsTest, ALargeRequestBehindABusyOneIsReadOnceItIsAnswered)
{
    // While a call is in progress its connection isn't read, and Qt buffers at most 64 KiB
    // of it: the rest waits in the operating system (design 0074). Once the call is
    // answered, all of it must still arrive.
    HttpClient client(port);
    client.initialize();
    const auto socket = connectHttp();
    QByteArray got;
    QObject::connect(socket.get(), &QTcpSocket::readyRead, [&] { got += socket->readAll(); });
    post(socket.get(), client.sessionId(),
         R"({"jsonrpc":"2.0","id":21,"method":"tools/call","params":{"name":"hold"}})");
    ASSERT_TRUE(waitUntil([&] { return held.size() == 1; }));
    const QString padding(qsizetype{ 1024 } * 1024,
                          QLatin1Char('p')); // far more than the read buffer
    post(socket.get(), client.sessionId(),
         QJsonDocument(QJsonObject{ { QStringLiteral("jsonrpc"), QStringLiteral("2.0") },
                                    { QStringLiteral("id"), 22 },
                                    { QStringLiteral("method"), QStringLiteral("ping") },
                                    { QStringLiteral("params"),
                                      QJsonObject{ { QStringLiteral("padding"), padding } } } })
                 .toJson(QJsonDocument::Compact));
    spin(100);
    held.first().finish(ToolResult::text(QStringLiteral("done")));
    EXPECT_TRUE(waitUntil([&] { return got.contains("done") && got.contains("\"id\":22"); }))
            << got.left(300).toStdString();
}
