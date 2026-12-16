// Streamable HTTP transport: HTTP parsing, sessions, SSE, security checks.

#include <sonde/server.h>

#include "testsupport.h"

#include <gtest/gtest.h>

#include <algorithm>

using namespace Sonde;
using namespace SondeTest;

namespace {

/// @brief Fixture with a server on an ephemeral HTTP port and an "echo" tool.
class HttpTest : public ::testing::Test
{
protected:
    /// @brief Starts the HTTP listener and registers tools.
    void SetUp() override
    {
        ASSERT_TRUE(server.listenHttp());
        port = server.httpPort();
        ToolDefinition def;
        def.name = QStringLiteral("echo");
        server.addTool(def, [](const QJsonObject &a) {
            return ToolResult::text(a.value(QStringLiteral("v")).toString());
        });
        ToolDefinition slow;
        slow.name = QStringLiteral("slow");
        server.addAsyncTool(slow, [](const ToolCall &call) {
            QTimer::singleShot(100, call.context(),
                               [call] { call.finish(ToolResult::text(QStringLiteral("slow"))); });
        });
        // As the conformance suite's test_tool_with_progress: three steps, then the answer,
        // or held for the test to finish (design 0118).
        ToolDefinition steps;
        steps.name = QStringLiteral("steps");
        server.addAsyncTool(steps, [this](const ToolCall &call) {
            call.reportProgress(0, 100);
            call.reportProgress(50, 100);
            call.reportProgress(100, 100);
            if (call.arguments().value(QStringLiteral("hold")).toBool()) {
                held << call;
            } else {
                call.finish(ToolResult::text(QStringLiteral("stepped")));
            }
        });
    }

    /// @brief A tools/call request body for @p tool, with @p token as its progress token if
    ///        it isn't null.
    static QJsonObject callWithProgress(int id, const QString &tool, const QJsonValue &token,
                                        const QJsonObject &arguments = { })
    {
        QJsonObject params{ { QStringLiteral("name"), tool },
                            { QStringLiteral("arguments"), arguments } };
        if (!token.isNull()) {
            params.insert(QStringLiteral("_meta"),
                          QJsonObject{ { QStringLiteral("progressToken"), token } });
        }
        return QJsonObject{ { QStringLiteral("jsonrpc"), QStringLiteral("2.0") },
                            { QStringLiteral("id"), id },
                            { QStringLiteral("method"), QStringLiteral("tools/call") },
                            { QStringLiteral("params"), params } };
    }

    /// @brief The headers of a session's POST that accepts either answer.
    static QList<QPair<QByteArray, QByteArray>> sessionHeaders(const QByteArray &session)
    {
        return { { "Mcp-Session-Id", session },
                 { "Content-Type", "application/json" },
                 { "Accept", "application/json, text/event-stream" } };
    }

    /// @brief The progress values in @p messages for @p token, in order.
    static QList<double> progressOf(const QList<QJsonObject> &messages, const QJsonValue &token)
    {
        QList<double> values;
        for (const QJsonObject &m : messages) {
            const QJsonObject params = m.value(QStringLiteral("params")).toObject();
            if (m.value(QStringLiteral("method")).toString()
                        == QLatin1StringView("notifications/progress")
                && params.value(QStringLiteral("progressToken")) == token) {
                values << params.value(QStringLiteral("progress")).toDouble();
            }
        }
        return values;
    }

    /// @brief A JSON-RPC request body.
    static QByteArray rpc(int id, const QString &method, const QJsonObject &params = { })
    {
        QJsonObject o{ { QStringLiteral("jsonrpc"), QStringLiteral("2.0") },
                       { QStringLiteral("id"), id },
                       { QStringLiteral("method"), method } };
        if (!params.isEmpty())
            o.insert(QStringLiteral("params"), params);
        return QJsonDocument(o).toJson(QJsonDocument::Compact);
    }

    Server server; ///< Server under test.
    quint16 port = 0; ///< HTTP port.
    QList<ToolCall> held; ///< Calls to "steps" with "hold", for the test to finish.
};

} // namespace

TEST_F(HttpTest, InitializeCreatesSession)
{
    HttpClient c(port);
    const QJsonObject r = c.initialize();
    EXPECT_FALSE(c.sessionId().isEmpty());
    EXPECT_TRUE(
            r.value(QStringLiteral("result")).toObject().contains(QStringLiteral("serverInfo")));
    EXPECT_EQ(server.sessionCount(), 1);

    const QJsonObject call =
            c.request(QStringLiteral("tools/call"),
                      { { QStringLiteral("name"), QStringLiteral("echo") },
                        { QStringLiteral("arguments"),
                          QJsonObject{ { QStringLiteral("v"), QStringLiteral("x") } } } });
    EXPECT_EQ(resultText(call.value(QStringLiteral("result")).toObject()), QStringLiteral("x"));
}

TEST_F(HttpTest, AsyncToolHoldsTheResponse)
{
    HttpClient c(port);
    c.initialize();
    const QJsonObject r = c.request(QStringLiteral("tools/call"),
                                    { { QStringLiteral("name"), QStringLiteral("slow") } });
    EXPECT_EQ(resultText(r.value(QStringLiteral("result")).toObject()), QStringLiteral("slow"));
}

TEST_F(HttpTest, SessionErrors)
{
    HttpResponse r = http(port, "POST", "/mcp", { }, rpc(1, QStringLiteral("ping")));
    EXPECT_EQ(r.status, 400);
    EXPECT_TRUE(r.json().value(QStringLiteral("error"))
                        .toObject()
                        .value(QStringLiteral("message"))
                        .toString()
                        .contains(QStringLiteral("Mcp-Session-Id")));
    r = http(port, "POST", "/mcp", { { "Mcp-Session-Id", "bogus" } },
             rpc(1, QStringLiteral("ping")));
    EXPECT_EQ(r.status, 404);
}

TEST_F(HttpTest, NotificationsGet202AndBatchesWork)
{
    HttpClient c(port);
    c.initialize();
    HttpResponse r = c.post(QJsonObject{
            { QStringLiteral("jsonrpc"), QStringLiteral("2.0") },
            { QStringLiteral("method"), QStringLiteral("notifications/initialized") } });
    EXPECT_EQ(r.status, 202);

    QJsonArray batch;
    batch.append(QJsonDocument::fromJson(rpc(10, QStringLiteral("ping"))).object());
    batch.append(QJsonObject{ { QStringLiteral("jsonrpc"), QStringLiteral("2.0") },
                              { QStringLiteral("method"), QStringLiteral("x") } });
    batch.append(
            QJsonDocument::fromJson(rpc(11, QStringLiteral("tools/call"),
                                        { { QStringLiteral("name"), QStringLiteral("slow") } }))
                    .object());
    r = c.post(batch);
    EXPECT_EQ(r.status, 200);
    const QJsonArray responses = QJsonDocument::fromJson(r.body).array();
    ASSERT_EQ(responses.size(), 2);
    EXPECT_EQ(responses.at(0).toObject().value(QStringLiteral("id")).toInt(), 10);
    EXPECT_EQ(responses.at(1).toObject().value(QStringLiteral("id")).toInt(), 11);
}

TEST_F(HttpTest, BadBodies)
{
    HttpClient c(port);
    c.initialize();
    HttpResponse r = http(port, "POST", "/mcp", { { "Mcp-Session-Id", c.sessionId() } }, "{nope");
    EXPECT_EQ(r.status, 400);
    EXPECT_EQ(r.json().value(QStringLiteral("error"))
                      .toObject()
                      .value(QStringLiteral("code"))
                      .toInt(),
              -32700);

    r = http(port, "POST", "/mcp", { { "Mcp-Session-Id", c.sessionId() } }, "[1]");
    EXPECT_EQ(r.status, 400);
    r = http(port, "POST", "/mcp", { { "Mcp-Session-Id", c.sessionId() } }, "[]");
    EXPECT_EQ(r.status, 400);

    const QJsonArray initBatch{
        QJsonDocument::fromJson(rpc(1, QStringLiteral("initialize"))).object(),
        QJsonDocument::fromJson(rpc(2, QStringLiteral("ping"))).object()
    };
    r = c.post(initBatch);
    EXPECT_EQ(r.status, 400);
}

TEST_F(HttpTest, RoutingAndMethods)
{
    EXPECT_EQ(http(port, "POST", "/other", { }, "{}").status, 404);
    EXPECT_EQ(http(port, "PUT", "/mcp").status, 405);
    EXPECT_EQ(http(port, "PUT", "/mcp").header("allow"), QByteArray("GET, POST, DELETE, OPTIONS"));
    EXPECT_EQ(http(port, "GET", "/mcp", { { "Accept", "application/json" } }).status, 405);
    EXPECT_EQ(http(port, "GET", "/mcp", { { "Accept", "text/event-stream" } }).status, 400);
    EXPECT_EQ(http(port, "GET", "/mcp",
                   { { "Accept", "text/event-stream" }, { "Mcp-Session-Id", "x" } })
                      .status,
              404);
    EXPECT_EQ(http(port, "DELETE", "/mcp", { { "Mcp-Session-Id", "x" } }).status, 404);
    // Query strings are ignored when routing.
    EXPECT_EQ(http(port, "POST", "/mcp?x=1", { }, "{}").status, 400);
}

TEST_F(HttpTest, OriginChecksAndCors)
{
    EXPECT_EQ(http(port, "POST", "/mcp", { { "Origin", "http://evil.example" } }, "{}").status,
              403);
    EXPECT_EQ(http(port, "POST", "/mcp", { { "Origin", "null" } }, "{}").status, 403);

    const HttpResponse pre =
            http(port, "OPTIONS", "/mcp", { { "Origin", "http://localhost:6274" } });
    EXPECT_EQ(pre.status, 204);
    EXPECT_EQ(pre.header("access-control-allow-origin"), QByteArray("http://localhost:6274"));
    EXPECT_TRUE(pre.header("access-control-allow-methods").contains("POST"));

    const HttpResponse post = http(port, "POST", "/mcp", { { "Origin", "http://127.0.0.1:1" } },
                                   rpc(1, QStringLiteral("initialize")));
    EXPECT_EQ(post.status, 200);
    EXPECT_EQ(post.header("access-control-expose-headers"), QByteArray("Mcp-Session-Id"));
    EXPECT_EQ(http(port, "OPTIONS", "/mcp", { { "Origin", "http://app.localhost" } }).status, 204);
    EXPECT_EQ(http(port, "OPTIONS", "/mcp", { { "Origin", "http://[::1]:3000" } }).status, 204);
}

TEST_F(HttpTest, MalformedRequests)
{
    const auto one = [&](const QByteArray &raw) {
        const auto r = rawHttp(port, raw);
        return r.isEmpty() ? 0 : r.constFirst().status;
    };
    EXPECT_EQ(one("GARBAGE\r\n\r\n"), 400);
    EXPECT_EQ(one("POST /mcp HTTP/1.1\r\nContent-Length: nope\r\n\r\n"), 413);
    EXPECT_EQ(one("POST /mcp HTTP/1.1\r\nContent-Length: 999999999999\r\n\r\n"), 413);
    EXPECT_EQ(one("POST /mcp HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\nzz\r\n"), 400);
    EXPECT_EQ(one("POST /mcp HTTP/1.1\r\nX: " + QByteArray(static_cast<qsizetype>(70) * 1024, 'a')),
              431);
}

TEST_F(HttpTest, ChunkedBodies)
{
    const QByteArray body = rpc(1, QStringLiteral("initialize"));
    const QByteArray a = body.left(10);
    const QByteArray b = body.mid(10);
    const QByteArray req =
            "POST /mcp HTTP/1.1\r\nTransfer-Encoding: chunked\r\nConnection: close\r\n\r\n"
            + QByteArray::number(a.size(), 16) + ";ext=1\r\n" + a + "\r\n"
            + QByteArray::number(b.size(), 16) + "\r\n" + b + "\r\n0\r\n\r\n";
    auto r = rawHttp(port, req);
    ASSERT_EQ(r.size(), 1);
    EXPECT_EQ(r.constFirst().status, 200);

    // With trailers.
    const QByteArray withTrailers =
            "POST /mcp HTTP/1.1\r\nTransfer-Encoding: chunked\r\nConnection: close\r\n\r\n"
            + QByteArray::number(body.size(), 16) + "\r\n" + body + "\r\n0\r\nX-T: 1\r\n\r\n";
    r = rawHttp(port, withTrailers);
    ASSERT_EQ(r.size(), 1);
    EXPECT_EQ(r.constFirst().status, 200);
}

TEST_F(HttpTest, PartialRequestsAndPipelining)
{
    QTcpSocket socket;
    QByteArray received;
    QObject::connect(&socket, &QTcpSocket::readyRead, [&] { received += socket.readAll(); });
    socket.connectToHost(QStringLiteral("127.0.0.1"), port);
    ASSERT_TRUE(waitUntil([&] { return socket.state() == QAbstractSocket::ConnectedState; }));

    const QByteArray body = rpc(1, QStringLiteral("initialize"));
    const QByteArray req = "POST /mcp HTTP/1.1\r\nContent-Length: "
            + QByteArray::number(body.size()) + "\r\n\r\n" + body;
    // Headers split across writes, then the body later.
    socket.write(req.left(20));
    socket.flush();
    spin(30);
    socket.write(req.mid(20, 40));
    socket.flush();
    spin(30);
    // Rest of the first request plus two pipelined requests in one write.
    socket.write(req.mid(60) + req + req);
    ASSERT_TRUE(waitUntil([&] { return received.count("HTTP/1.1 200") == 3; }));
}

TEST_F(HttpTest, PipelinedAsyncRequests)
{
    HttpClient c(port);
    c.initialize();
    const QByteArray body = rpc(5, QStringLiteral("tools/call"),
                                { { QStringLiteral("name"), QStringLiteral("slow") } });
    const QByteArray one = "POST /mcp HTTP/1.1\r\nMcp-Session-Id: " + c.sessionId()
            + "\r\nContent-Length: " + QByteArray::number(body.size()) + "\r\n\r\n" + body;
    const auto r = rawHttp(port, one + one, 2);
    ASSERT_EQ(r.size(), 2);
    EXPECT_EQ(r.at(0).status, 200);
    EXPECT_EQ(r.at(1).status, 200);
}

TEST_F(HttpTest, Http10ClosesConnection)
{
    const QByteArray body = rpc(1, QStringLiteral("initialize"));
    const auto r = rawHttp(port,
                           "POST /mcp HTTP/1.0\r\nContent-Length: "
                                   + QByteArray::number(body.size()) + "\r\n\r\n" + body);
    ASSERT_EQ(r.size(), 1);
    EXPECT_EQ(r.constFirst().header("connection"), QByteArray("close"));
}

TEST_F(HttpTest, SseStreamReceivesNotificationsAndIsReplaced)
{
    HttpClient c(port);
    c.initialize();
    c.request(QStringLiteral("logging/setLevel"),
              { { QStringLiteral("level"), QStringLiteral("debug") } });
    SseStream first(port, c.sessionId());
    ASSERT_EQ(first.waitForStatus(), 200);
    server.sendLogMessage(LogLevel::Info, QStringLiteral("t"), QStringLiteral("hello"));
    ASSERT_TRUE(first.waitForMessage(QStringLiteral("notifications/message")));

    SseStream second(port, c.sessionId());
    ASSERT_EQ(second.waitForStatus(), 200);
    EXPECT_TRUE(waitUntil([&] { return first.isClosed(); }));
    server.sendLogMessage(LogLevel::Info, QStringLiteral("t"), QStringLiteral("again"));
    EXPECT_TRUE(second.waitForMessage(QStringLiteral("notifications/message")));

    // Ending the session closes its stream.
    EXPECT_EQ(http(port, "DELETE", "/mcp", { { "Mcp-Session-Id", c.sessionId() } }).status, 200);
    EXPECT_TRUE(waitUntil([&] { return second.isClosed(); }));
    EXPECT_EQ(server.sessionCount(), 0);
    EXPECT_EQ(c.post(QJsonDocument::fromJson(rpc(3, QStringLiteral("ping"))).object()).status, 404);
}

TEST_F(HttpTest, SseStreamCorsAndClientDisconnect)
{
    HttpClient c(port);
    c.initialize();
    {
        QTcpSocket s;
        QByteArray got;
        QObject::connect(&s, &QTcpSocket::readyRead, [&] { got += s.readAll(); });
        s.connectToHost(QStringLiteral("127.0.0.1"), port);
        ASSERT_TRUE(waitUntil([&] { return s.state() == QAbstractSocket::ConnectedState; }));
        s.write("GET /mcp HTTP/1.1\r\nAccept: text/event-stream\r\nOrigin: "
                "http://localhost\r\nMcp-Session-Id: "
                + c.sessionId() + "\r\n\r\n");
        ASSERT_TRUE(waitUntil([&] { return got.contains("stream open"); }));
        EXPECT_TRUE(got.contains("Access-Control-Allow-Origin: http://localhost"));
        s.disconnectFromHost();
    }
    spin(100);
    // Session survives the dropped stream; notifications are just not delivered.
    server.sendLogMessage(LogLevel::Emergency, QString(), QStringLiteral("nobody listening"));
    EXPECT_TRUE(c.request(QStringLiteral("ping")).contains(QStringLiteral("result")));
}

TEST_F(HttpTest, ClientDisconnectBeforeAsyncReply)
{
    HttpClient c(port);
    c.initialize();
    {
        QTcpSocket s;
        s.connectToHost(QStringLiteral("127.0.0.1"), port);
        ASSERT_TRUE(waitUntil([&] { return s.state() == QAbstractSocket::ConnectedState; }));
        const QByteArray body = rpc(9, QStringLiteral("tools/call"),
                                    { { QStringLiteral("name"), QStringLiteral("slow") } });
        s.write("POST /mcp HTTP/1.1\r\nMcp-Session-Id: " + c.sessionId()
                + "\r\nContent-Length: " + QByteArray::number(body.size()) + "\r\n\r\n" + body);
        s.flush();
        spin(20);
        s.abort();
    }
    spin(200); // the reply arrives after the socket is gone
    EXPECT_TRUE(c.request(QStringLiteral("ping")).contains(QStringLiteral("result")));
}

TEST_F(HttpTest, TransportClosedWithOpenStreams)
{
    HttpClient c(port);
    c.initialize();
    SseStream stream(port, c.sessionId());
    ASSERT_EQ(stream.waitForStatus(), 200);
    server.close();
    EXPECT_TRUE(waitUntil([&] { return stream.isClosed(); }));
}

TEST_F(HttpTest, LocalSessionsAreNotReachableOverHttp)
{
    const QString n = uniqueName(QStringLiteral("mixed"));
    ASSERT_TRUE(server.listenLocal(n));
    LocalClient local(n);
    local.initialize();
    ASSERT_TRUE(waitUntil([&] { return server.sessionCount() == 1; }));
    // Learn the local session id through a tool.
    QString sid;
    ToolDefinition def;
    def.name = QStringLiteral("whoami");
    server.addAsyncTool(def, [&](const ToolCall &call) {
        sid = call.sessionId();
        call.finish(ToolResult());
    });
    local.callTool(QStringLiteral("whoami"));
    ASSERT_FALSE(sid.isEmpty());
    EXPECT_EQ(http(port, "POST", "/mcp", { { "Mcp-Session-Id", sid.toLatin1() } },
                   rpc(1, QStringLiteral("ping")))
                      .status,
              404);
    EXPECT_EQ(http(port, "GET", "/mcp",
                   { { "Accept", "text/event-stream" }, { "Mcp-Session-Id", sid.toLatin1() } })
                      .status,
              404);
}

TEST_F(HttpTest, HugeChunkSizeIsRejectedWithoutOverflow)
{
    // One real chunk, then a chunk size of LLONG_MAX: the limit check must not overflow.
    const auto r = rawHttp(port,
                           "POST /mcp HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n"
                           "1\r\nx\r\n7fffffffffffffff\r\n");
    ASSERT_EQ(r.size(), 1);
    EXPECT_EQ(r.constFirst().status, 400);
}

TEST_F(HttpTest, AModernRequestInABatchIsRefused)
{
    // 2026-07-28 has no batches; one inside a legacy session's batch gets an error, not a POST
    // held for ever by a subscriptions/listen (design 0073). Served alone, see test_modernhttp.
    const QJsonObject meta{
        { QStringLiteral("_meta"),
          QJsonObject{ { QStringLiteral("io.modelcontextprotocol/protocolVersion"),
                         QStringLiteral("2026-07-28") },
                       { QStringLiteral("io.modelcontextprotocol/clientCapabilities"),
                         QJsonObject() } } }
    };
    HttpClient c(port);
    c.initialize();
    const auto object = [](const QByteArray &json) {
        return QJsonDocument::fromJson(json).object();
    };
    const HttpResponse r =
            c.post(QJsonArray{ object(rpc(7, QStringLiteral("subscriptions/listen"), meta)),
                               object(rpc(8, QStringLiteral("tools/list"))) });
    ASSERT_EQ(r.status, 200);
    const QJsonArray answers = QJsonDocument::fromJson(r.body).array();
    ASSERT_EQ(answers.size(), 2);
    EXPECT_EQ(answers.at(0)
                      .toObject()
                      .value(QStringLiteral("error"))
                      .toObject()
                      .value(QStringLiteral("code"))
                      .toInt(),
              -32600);
}

TEST_F(HttpTest, ProgressStreamsTheAnswerAheadOfIt)
{
    // Design 0118: with no GET stream open, a call's progress still arrives, on the POST's
    // answer, before the result, and the stream ends with the result.
    HttpClient c(port);
    c.initialize();
    const QJsonValue token = QStringLiteral("progress-test-1");
    const StreamedPost p(port,
                         QJsonDocument(callWithProgress(5, QStringLiteral("steps"), token))
                                 .toJson(QJsonDocument::Compact),
                         sessionHeaders(c.sessionId()));
    ASSERT_TRUE(p.waitFor(QString()));
    EXPECT_TRUE(p.head().startsWith("HTTP/1.1 200"));
    EXPECT_TRUE(p.head().contains("Content-Type: text/event-stream"));
    EXPECT_EQ(progressOf(p.messages(), token), (QList<double>{ 0, 50, 100 }));
    const qsizetype answer = p.find(QString());
    EXPECT_EQ(answer, p.messages().size() - 1);
    EXPECT_EQ(p.messages().at(answer).value(QStringLiteral("id")).toInt(), 5);
    EXPECT_EQ(resultText(p.messages().at(answer).value(QStringLiteral("result")).toObject()),
              QStringLiteral("stepped"));
    EXPECT_TRUE(p.waitForClose());
    // The session goes on, on another connection.
    EXPECT_TRUE(c.request(QStringLiteral("ping")).contains(QStringLiteral("result")));
}

TEST_F(HttpTest, ACallWithoutProgressIsAnsweredWithJson)
{
    HttpClient c(port);
    c.initialize();
    // A token, but no progress: plain JSON, as before (decision 1).
    const StreamedPost p(
            port,
            QJsonDocument(callWithProgress(6, QStringLiteral("echo"), 7,
                                           { { QStringLiteral("v"), QStringLiteral("x") } }))
                    .toJson(QJsonDocument::Compact),
            sessionHeaders(c.sessionId()));
    ASSERT_TRUE(p.waitFor(QString()));
    EXPECT_TRUE(p.head().contains("Content-Type: application/json"));
    EXPECT_EQ(p.messages().size(), 1);
}

TEST_F(HttpTest, ProgressNeverGoesOnTheGetStream)
{
    HttpClient c(port);
    c.initialize();
    c.request(QStringLiteral("logging/setLevel"),
              { { QStringLiteral("level"), QStringLiteral("debug") } });
    SseStream get(port, c.sessionId());
    ASSERT_EQ(get.waitForStatus(), 200);

    const QJsonValue token = 3;
    StreamedPost p(port,
                   QJsonDocument(callWithProgress(8, QStringLiteral("steps"), token,
                                                  { { QStringLiteral("hold"), true } }))
                           .toJson(QJsonDocument::Compact),
                   sessionHeaders(c.sessionId()));
    ASSERT_TRUE(waitUntil([&] { return progressOf(p.messages(), token).size() == 3; }));
    // Its client gave up: progress after that goes nowhere, not to the GET stream.
    p.close();
    ASSERT_TRUE(waitUntil([&] { return held.size() == 1; }));
    held.constFirst().reportProgress(75, 100);
    held.takeFirst().finish(ToolResult::text(QStringLiteral("late")));

    // The GET stream is in order: by this message, anything sent to it before has arrived.
    server.sendLogMessage(LogLevel::Info, QStringLiteral("t"), QStringLiteral("marker"));
    ASSERT_TRUE(get.waitForMessage(QStringLiteral("notifications/message")));
    EXPECT_TRUE(progressOf(get.messages(), token).isEmpty());
    EXPECT_TRUE(c.request(QStringLiteral("ping")).contains(QStringLiteral("result")));
}

TEST_F(HttpTest, ABatchStreamsEachAnswer)
{
    // 2025-03-26 batches: each answer is an event of its own, and the stream ends after the
    // last (decision 4).
    HttpClient c(port);
    c.initialize();
    const QJsonValue token = QStringLiteral("b");
    QJsonArray batch;
    batch.append(QJsonDocument::fromJson(rpc(20, QStringLiteral("ping"))).object());
    batch.append(callWithProgress(21, QStringLiteral("steps"), token,
                                  { { QStringLiteral("hold"), true } }));
    batch.append(
            QJsonDocument::fromJson(rpc(22, QStringLiteral("tools/call"),
                                        { { QStringLiteral("name"), QStringLiteral("slow") } }))
                    .object());
    const StreamedPost p(port, QJsonDocument(batch).toJson(QJsonDocument::Compact),
                         sessionHeaders(c.sessionId()));
    ASSERT_TRUE(waitUntil([&] { return progressOf(p.messages(), token).size() == 3; }));
    EXPECT_TRUE(p.head().contains("Content-Type: text/event-stream"));
    ASSERT_TRUE(waitUntil([&] { return held.size() == 1; }));
    held.takeFirst().finish(ToolResult::text(QStringLiteral("done")));
    ASSERT_TRUE(p.waitForClose());

    QList<int> ids;
    for (const QJsonObject &m : p.messages()) {
        if (!m.contains(QStringLiteral("method")))
            ids << m.value(QStringLiteral("id")).toInt();
    }
    std::sort(ids.begin(), ids.end());
    EXPECT_EQ(ids, (QList<int>{ 20, 21, 22 }));
    qsizetype answer21 = -1;
    qsizetype lastProgress = -1;
    for (qsizetype i = 0; i < p.messages().size(); ++i) {
        const QJsonObject &m = p.messages().at(i);
        if (m.value(QStringLiteral("id")).toInt() == 21 && !m.contains(QStringLiteral("method")))
            answer21 = i;
        if (m.value(QStringLiteral("method")).toString()
            == QLatin1StringView("notifications/progress"))
            lastProgress = i;
    }
    EXPECT_LT(lastProgress, answer21);
}

TEST_F(HttpTest, ARequestPipelinedBehindAStreamIsDropped)
{
    // As for 2026-07-28: the stream says Connection: close, so a request sent behind it on
    // the same connection isn't answered there, and doesn't stop the stream either.
    HttpClient c(port);
    c.initialize();
    const QJsonValue token = 1;
    StreamedPost p(port,
                   QJsonDocument(callWithProgress(8, QStringLiteral("steps"), token,
                                                  { { QStringLiteral("hold"), true } }))
                           .toJson(QJsonDocument::Compact),
                   sessionHeaders(c.sessionId()));
    ASSERT_TRUE(waitUntil([&] { return progressOf(p.messages(), token).size() == 3; }));
    EXPECT_TRUE(p.head().contains("Connection: close"));
    const QByteArray next = rpc(9, QStringLiteral("ping"));
    QByteArray request = "POST /mcp HTTP/1.1\r\nHost: localhost\r\nContent-Length: "
            + QByteArray::number(next.size()) + "\r\n";
    for (const auto &h : sessionHeaders(c.sessionId()))
        request += h.first + ": " + h.second + "\r\n";
    ASSERT_TRUE(p.send(request + "\r\n" + next));
    // By another connection's answer, the server has read those bytes.
    EXPECT_TRUE(c.request(QStringLiteral("ping")).contains(QStringLiteral("result")));
    ASSERT_EQ(held.size(), 1);
    held.takeFirst().finish(ToolResult::text(QStringLiteral("done")));
    ASSERT_TRUE(p.waitForClose());
    QList<int> ids;
    for (const QJsonObject &m : p.messages()) {
        if (!m.contains(QStringLiteral("method")))
            ids << m.value(QStringLiteral("id")).toInt();
    }
    EXPECT_EQ(ids, (QList<int>{ 8 }));
}

TEST_F(HttpTest, AReusedIdLeavesTheRunningCallsProgressAlone)
{
    HttpClient c(port);
    c.initialize();
    const QJsonValue token = QStringLiteral("first");
    const StreamedPost p(port,
                         QJsonDocument(callWithProgress(8, QStringLiteral("steps"), token,
                                                        { { QStringLiteral("hold"), true } }))
                                 .toJson(QJsonDocument::Compact),
                         sessionHeaders(c.sessionId()));
    ASSERT_TRUE(waitUntil([&] { return progressOf(p.messages(), token).size() == 3; }));
    // The same id again, while the first runs: refused (design 0074).
    const HttpResponse again = c.post(callWithProgress(8, QStringLiteral("echo"), 2));
    EXPECT_TRUE(QJsonDocument::fromJson(again.body).object().contains(QStringLiteral("error")));
    // The first call's progress still goes on its own answer.
    ASSERT_EQ(held.size(), 1);
    held.constFirst().reportProgress(75, 100);
    EXPECT_TRUE(waitUntil([&] { return progressOf(p.messages(), token).size() == 4; }));
    held.takeFirst().finish(ToolResult::text(QStringLiteral("done")));
    EXPECT_TRUE(p.waitForClose());
}

TEST_F(HttpTest, ACancelledStreamEndsWithoutAnAnswer)
{
    // As a 2026-07-28 stream does: a cancelled request isn't answered (cancellation, SHOULD
    // NOT), and its stream ends; only a JSON answer needs the error (design 0074).
    HttpClient c(port);
    c.initialize();
    const QJsonValue token = QStringLiteral("c");
    const StreamedPost p(port,
                         QJsonDocument(callWithProgress(8, QStringLiteral("steps"), token,
                                                        { { QStringLiteral("hold"), true } }))
                                 .toJson(QJsonDocument::Compact),
                         sessionHeaders(c.sessionId()));
    ASSERT_TRUE(waitUntil([&] { return progressOf(p.messages(), token).size() == 3; }));
    EXPECT_EQ(c.post(QJsonObject{ { QStringLiteral("jsonrpc"), QStringLiteral("2.0") },
                                  { QStringLiteral("method"),
                                    QStringLiteral("notifications/cancelled") },
                                  { QStringLiteral("params"),
                                    QJsonObject{ { QStringLiteral("requestId"), 8 } } } })
                      .status,
              202);
    ASSERT_TRUE(p.waitForClose());
    EXPECT_EQ(p.find(QString()), -1);
    held.clear();
}
