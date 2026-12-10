// MCP 2026-07-28 over Streamable HTTP (design 0073, phase 2): a POST without a session, its
// headers checked against its body, 404 for an unknown method, the answer streamed once it
// has a notification to send, closing the stream cancelling the request, and the Events
// extension over HTTP (design 0075, phase 2).

#include <sonde/eventsource.h>
#include <sonde/server.h>

#include "testsupport.h"

#include <QtCore/QJsonArray>
#include <QtNetwork/QTcpSocket>

#include <gtest/gtest.h>

using namespace Sonde;
using namespace SondeTest;

namespace {

/// @brief The protocol version without a handshake.
constexpr QLatin1StringView kVersion("2026-07-28");
/// @brief The _meta key tagging a notification with its subscription.
constexpr QLatin1StringView kSubscriptionId("io.modelcontextprotocol/subscriptionId");

/// @brief The _meta a 2026-07-28 client puts in every request.
QJsonObject modernMeta(const QString &version = QString(kVersion))
{
    return { { QStringLiteral("io.modelcontextprotocol/protocolVersion"), version },
             { QStringLiteral("io.modelcontextprotocol/clientCapabilities"), QJsonObject() } };
}

/// @brief A 2026-07-28 request body for @p method, with the _meta in @p params.
QByteArray modernBody(const QJsonValue &id, const QString &method, QJsonObject params = { },
                      const QJsonObject &meta = modernMeta())
{
    params.insert(QStringLiteral("_meta"), meta);
    return QJsonDocument(QJsonObject{ { QStringLiteral("jsonrpc"), QStringLiteral("2.0") },
                                      { QStringLiteral("id"), id },
                                      { QStringLiteral("method"), method },
                                      { QStringLiteral("params"), params } })
            .toJson(QJsonDocument::Compact);
}

/// @brief The headers a 2026-07-28 client sends with @p method (and Mcp-Name @p name, if
///        any), with @p version as MCP-Protocol-Version.
QList<QPair<QByteArray, QByteArray>> modernHeaders(const QString &method,
                                                   const QByteArray &name = { },
                                                   const QByteArray &version = "2026-07-28")
{
    QList<QPair<QByteArray, QByteArray>> h{
        { "Content-Type", "application/json" },
        { "Accept", "application/json, text/event-stream" },
        { "MCP-Protocol-Version", version },
        { "Mcp-Method", method.toUtf8() },
    };
    if (!name.isEmpty())
        h.append({ "Mcp-Name", name });
    return h;
}

/// @brief The JSON-RPC error code of @p response (0 if it isn't an error).
int errorCode(const QJsonObject &response)
{
    return response.value(QStringLiteral("error")).toObject().value(QStringLiteral("code")).toInt();
}

/// @brief One 2026-07-28 POST whose answer may be a server-sent-event stream: its messages
///        are collected as they arrive.
class ModernPost
{
public:
    /// @brief Sends @p body to 127.0.0.1:@p port with @p headers.
    ModernPost(quint16 port, const QByteArray &body,
               const QList<QPair<QByteArray, QByteArray>> &headers)
    {
        QObject::connect(&m_socket, &QTcpSocket::readyRead, [this] { onReadyRead(); });
        m_socket.connectToHost(QHostAddress::LocalHost, port);
        QByteArray request = "POST /mcp HTTP/1.1\r\nHost: localhost\r\nContent-Length: "
                + QByteArray::number(body.size()) + "\r\n";
        for (const auto &h : headers)
            request += h.first + ": " + h.second + "\r\n";
        m_socket.write(request + "\r\n" + body);
    }

    /// @brief Waits until a message with @p method (or a response, for an empty one) arrived.
    bool waitFor(const QString &method, int timeoutMs = 5000) const
    {
        return waitUntil([&] { return find(method) >= 0; }, timeoutMs);
    }
    /// @brief The index of the first message with @p method (a response if empty), or -1.
    qsizetype find(const QString &method) const
    {
        for (qsizetype i = 0; i < m_messages.size(); ++i) {
            const QJsonObject &m = m_messages.at(i);
            if (method.isEmpty() ? !m.contains(QStringLiteral("method"))
                                 : m.value(QStringLiteral("method")).toString() == method)
                return i;
        }
        return -1;
    }
    /// @brief Waits until the server has closed the connection.
    bool waitForClose(int timeoutMs = 5000) const
    {
        return waitUntil([&] { return m_socket.state() == QAbstractSocket::UnconnectedState; },
                         timeoutMs);
    }
    /// @brief Closes the connection, as a client giving up does.
    void close() { m_socket.abort(); }
    /// @brief Sends @p bytes on the POST's connection, after its request, and waits until
    ///        they have left: on loopback, the server can read them from then on.
    bool send(const QByteArray &bytes)
    {
        m_socket.write(bytes);
        return waitUntil([this] { return m_socket.bytesToWrite() == 0; });
    }

    /// @brief The response head, once it arrived.
    const QByteArray &head() const { return m_head; }
    /// @brief The messages so far.
    const QList<QJsonObject> &messages() const { return m_messages; }

private:
    /// @brief Splits the head off, then the events.
    void onReadyRead()
    {
        m_buffer += m_socket.readAll();
        if (m_head.isEmpty()) {
            const qsizetype end = m_buffer.indexOf("\r\n\r\n");
            if (end < 0)
                return;
            m_head = m_buffer.left(end);
            m_buffer.remove(0, end + 4);
        }
        if (!m_head.contains("text/event-stream")) {
            if (const QJsonDocument doc = QJsonDocument::fromJson(m_buffer); doc.isObject()) {
                m_messages.append(doc.object());
                m_buffer.clear();
            }
            return;
        }
        for (qsizetype end = m_buffer.indexOf("\n\n"); end >= 0; end = m_buffer.indexOf("\n\n")) {
            const QByteArray event = m_buffer.left(end);
            m_buffer.remove(0, end + 2);
            for (const QByteArray &line : event.split('\n')) {
                if (line.startsWith("data: "))
                    m_messages.append(QJsonDocument::fromJson(line.mid(6)).object());
            }
        }
    }

    QTcpSocket m_socket; ///< The POST's connection.
    QByteArray m_buffer; ///< Received bytes not yet parsed.
    QByteArray m_head; ///< Status line and headers.
    QList<QJsonObject> m_messages; ///< Parsed messages.
};

/// @brief A server on an ephemeral HTTP port, with a tool, an asynchronous tool that waits
///        to be released, a resource and an event source.
class ModernHttpTest : public ::testing::Test
{
protected:
    /// @brief Registers everything and starts listening.
    void SetUp() override
    {
        server.setServerInfo(QStringLiteral("modern-http"), QStringLiteral("1.0"));
        ToolDefinition echo;
        echo.name = QStringLiteral("echo");
        server.addTool(echo, [](const QJsonObject &) { return ToolResult::text("hi"); });
        ToolDefinition wait;
        wait.name = QStringLiteral("wait");
        server.addAsyncTool(wait, [this](const ToolCall &call) {
            sessionIds << call.sessionId();
            call.onCancelled([this] { ++cancelled; });
            call.reportProgress(1, 2, QStringLiteral("started"));
            waiting << call;
        });
        ResourceDefinition res;
        res.uri = QStringLiteral("app://state");
        server.addResource(res, [](const QString &) {
            return ResourceContents::fromText(QStringLiteral("state"), QString());
        });
        source = new EventSource(QStringLiteral("orders"), QStringLiteral("orders placed"));
        server.addEventSource(source);
        QObject::connect(&server, &Server::sessionStarted, [this] { ++started; });
        ASSERT_TRUE(server.listenHttp());
        port = server.httpPort();
    }

    /// @brief POSTs a 2026-07-28 request with the right headers, and waits for the answer.
    HttpResponse post(const QString &method, const QJsonObject &params = { },
                      const QByteArray &name = { }) const
    {
        return http(port, "POST", "/mcp", modernHeaders(method, name),
                    modernBody(1, method, params));
    }

    Server server; ///< The server under test.
    quint16 port = 0; ///< Its HTTP port.
    EventSource *source = nullptr; ///< Its "orders" source (owned by the server).
    QList<ToolCall> waiting; ///< Calls of the wait tool, not finished yet.
    QStringList sessionIds; ///< ToolCall::sessionId() of each call of the wait tool.
    int cancelled = 0; ///< Calls of the wait tool cancelled.
    int started = 0; ///< sessionStarted signals.
};

} // namespace

TEST_F(ModernHttpTest, RequestsNeedNoSessionAndTheApplicationSeesNone)
{
    const HttpResponse discover = post(QStringLiteral("server/discover"));
    ASSERT_EQ(discover.status, 200);
    EXPECT_EQ(discover.header("content-type"), "application/json");
    EXPECT_TRUE(discover.header("mcp-session-id").isEmpty());
    const QJsonObject result = discover.json().value(QStringLiteral("result")).toObject();
    EXPECT_EQ(result.value(QStringLiteral("resultType")).toString(), QStringLiteral("complete"));
    EXPECT_EQ(result.value(QStringLiteral("supportedVersions")).toArray(),
              QJsonArray{ QString(kVersion) });

    const HttpResponse call = post(QStringLiteral("tools/call"),
                                   { { QStringLiteral("name"), QStringLiteral("echo") } }, "echo");
    ASSERT_EQ(call.status, 200);
    EXPECT_EQ(resultText(call.json().value(QStringLiteral("result")).toObject()),
              QStringLiteral("hi"));
    const HttpResponse read =
            post(QStringLiteral("resources/read"),
                 { { QStringLiteral("uri"), QStringLiteral("app://state") } }, "app://state");
    EXPECT_EQ(read.status, 200);
    EXPECT_FALSE(read.json().value(QStringLiteral("result")).toObject().isEmpty());

    // Decision 3: no session, so nothing for the application to list or be told of.
    spin(50);
    EXPECT_EQ(server.sessionCount(), 0);
    EXPECT_TRUE(server.sessions().isEmpty());
    EXPECT_EQ(started, 0);
}

TEST_F(ModernHttpTest, ASessionIdIsIgnored)
{
    QList<QPair<QByteArray, QByteArray>> headers = modernHeaders(QStringLiteral("tools/list"));
    headers.append(qMakePair(QByteArray("Mcp-Session-Id"), QByteArray("no-such-session")));
    const HttpResponse r =
            http(port, "POST", "/mcp", headers, modernBody(1, QStringLiteral("tools/list")));
    EXPECT_EQ(r.status, 200);
    EXPECT_EQ(
            r.json().value(QStringLiteral("result")).toObject().value(QStringLiteral("resultType")),
            QStringLiteral("complete"));
}

TEST_F(ModernHttpTest, AnUnknownMethodIs404)
{
    const HttpResponse r = post(QStringLiteral("nothing/here"));
    EXPECT_EQ(r.status, 404);
    EXPECT_EQ(errorCode(r.json()), -32601);
    // Removed in 2026-07-28, so unknown too.
    EXPECT_EQ(post(QStringLiteral("ping")).status, 404);
}

TEST_F(ModernHttpTest, MissingOrMismatchedHeadersAreRejected)
{
    const QByteArray body = modernBody(3, QStringLiteral("tools/call"),
                                       { { QStringLiteral("name"), QStringLiteral("echo") } });
    const auto without = [](QList<QPair<QByteArray, QByteArray>> h, const QByteArray &name) {
        h.removeIf([&](const auto &p) { return p.first == name; });
        return h;
    };
    const auto withName = [](const QByteArray &name) {
        return modernHeaders(QStringLiteral("tools/call"), name);
    };
    const QList<QList<QPair<QByteArray, QByteArray>>> bad{
        without(withName("echo"), "MCP-Protocol-Version"),
        without(withName("echo"), "Mcp-Method"),
        modernHeaders(QStringLiteral("tools/list"), "echo"), // Mcp-Method differs
        modernHeaders(QStringLiteral("tools/call")), // no Mcp-Name
        withName("other"), // Mcp-Name differs
    };
    for (const auto &headers : bad) {
        const HttpResponse r = http(port, "POST", "/mcp", headers, body);
        EXPECT_EQ(r.status, 400);
        EXPECT_EQ(errorCode(r.json()), -32020) << r.body.toStdString();
        EXPECT_EQ(r.json().value(QStringLiteral("id")).toInt(), 3);
    }
    // The header's version differs from the body's.
    const HttpResponse r =
            http(port, "POST", "/mcp",
                 modernHeaders(QStringLiteral("tools/call"), "echo", "2025-11-25"), body);
    EXPECT_EQ(r.status, 400);
    EXPECT_EQ(errorCode(r.json()), -32020);
}

TEST_F(ModernHttpTest, AnEncodedNameIsDecodedBeforeComparing)
{
    ToolDefinition def;
    def.name = QStringLiteral("grüße");
    server.addTool(def, [](const QJsonObject &) { return ToolResult::text("hallo"); });
    const QByteArray encoded = "=?base64?" + QStringLiteral("grüße").toUtf8().toBase64() + "?=";
    const HttpResponse r = post(QStringLiteral("tools/call"),
                                { { QStringLiteral("name"), QStringLiteral("grüße") } }, encoded);
    EXPECT_EQ(r.status, 200);
    EXPECT_EQ(resultText(r.json().value(QStringLiteral("result")).toObject()),
              QStringLiteral("hallo"));
}

TEST_F(ModernHttpTest, AnUnsupportedVersionOrMissingCapabilitiesIs400)
{
    HttpResponse r = http(port, "POST", "/mcp",
                          modernHeaders(QStringLiteral("tools/list"), { }, "2099-01-01"),
                          modernBody(1, QStringLiteral("tools/list"), { },
                                     modernMeta(QStringLiteral("2099-01-01"))));
    EXPECT_EQ(r.status, 400);
    EXPECT_EQ(errorCode(r.json()), -32022);
    EXPECT_EQ(r.json().value(QStringLiteral("error"))
                      .toObject()
                      .value(QStringLiteral("data"))
                      .toObject()
                      .value(QStringLiteral("supported"))
                      .toArray(),
              QJsonArray{ QString(kVersion) });

    r = http(port, "POST", "/mcp", modernHeaders(QStringLiteral("tools/list")),
             modernBody(1, QStringLiteral("tools/list"), { },
                        { { QStringLiteral("io.modelcontextprotocol/protocolVersion"),
                            QString(kVersion) } }));
    EXPECT_EQ(r.status, 400);
    EXPECT_EQ(errorCode(r.json()), -32602);
}

TEST_F(ModernHttpTest, BatchesAndResponsesAreRejectedAndNotificationsAccepted)
{
    const QList<QPair<QByteArray, QByteArray>> headers =
            modernHeaders(QStringLiteral("tools/list"));
    const QByteArray one = modernBody(1, QStringLiteral("tools/list"));
    EXPECT_EQ(http(port, "POST", "/mcp", headers, "[" + one + "," + one + "]").status, 400);
    EXPECT_EQ(http(port, "POST", "/mcp", headers, R"({"jsonrpc":"2.0","id":1,"result":{}})").status,
              400);
    EXPECT_EQ(http(port, "POST", "/mcp", headers,
                   R"({"jsonrpc":"2.0","method":"notifications/cancelled",)"
                   R"("params":{"requestId":1}})")
                      .status,
              202);
}

TEST_F(ModernHttpTest, WithAnApprovalHandlerAClientMustUseASession)
{
    int asked = 0;
    server.setSessionApproval([&](const SessionRequest &r) {
        ++asked;
        r.approve();
    });
    const HttpResponse r = post(QStringLiteral("server/discover"));
    EXPECT_EQ(r.status, 400);
    // Not a 2026-07-28 error, so a dual-era client falls back to initialize (decision 2).
    EXPECT_EQ(errorCode(r.json()), -32600);
    EXPECT_EQ(asked, 0);
    HttpClient c(port);
    EXPECT_TRUE(c.initialize().contains(QStringLiteral("result")));
    EXPECT_EQ(asked, 1);
}

TEST_F(ModernHttpTest, ProgressStreamsTheAnswerWhichEndsIt)
{
    const QJsonObject params{ { QStringLiteral("name"), QStringLiteral("wait") } };
    QJsonObject meta = modernMeta();
    meta.insert(QStringLiteral("progressToken"), QStringLiteral("p1"));
    const ModernPost p(port, modernBody(5, QStringLiteral("tools/call"), params, meta),
                       modernHeaders(QStringLiteral("tools/call"), "wait"));
    ASSERT_TRUE(p.waitFor(QStringLiteral("notifications/progress")));
    EXPECT_TRUE(p.head().startsWith("HTTP/1.1 200"));
    EXPECT_TRUE(p.head().contains("Content-Type: text/event-stream"));
    ASSERT_EQ(waiting.size(), 1);
    // decision 3: no session to name
    EXPECT_TRUE(sessionIds.constFirst().isEmpty());

    waiting.takeFirst().finish(ToolResult::text(QStringLiteral("done")));
    ASSERT_TRUE(p.waitFor(QString()));
    const QJsonObject response = p.messages().at(p.find(QString()));
    EXPECT_EQ(response.value(QStringLiteral("id")).toInt(), 5);
    EXPECT_EQ(resultText(response.value(QStringLiteral("result")).toObject()),
              QStringLiteral("done"));
    EXPECT_LT(p.find(QStringLiteral("notifications/progress")), p.find(QString()));
    EXPECT_TRUE(p.waitForClose());
}

TEST_F(ModernHttpTest, ARequestSentBehindAStreamDoesNotEndIt)
{
    // The review of 1.15.0: a request pipelined on the connection of one whose answer became
    // a stream isn't answered there (the stream says Connection: close, so the client sends
    // it again elsewhere), and doesn't cancel the one streaming either.
    QJsonObject meta = modernMeta();
    meta.insert(QStringLiteral("progressToken"), 1);
    ModernPost p(port,
                 modernBody(5, QStringLiteral("tools/call"),
                            { { QStringLiteral("name"), QStringLiteral("wait") } }, meta),
                 modernHeaders(QStringLiteral("tools/call"), "wait"));
    ASSERT_TRUE(p.waitFor(QStringLiteral("notifications/progress")));
    EXPECT_TRUE(p.head().contains("Connection: close"));
    const QByteArray next = modernBody(6, QStringLiteral("tools/list"));
    QByteArray request = "POST /mcp HTTP/1.1\r\nHost: localhost\r\nContent-Length: "
            + QByteArray::number(next.size()) + "\r\n";
    for (const auto &h : modernHeaders(QStringLiteral("tools/list")))
        request += h.first + ": " + h.second + "\r\n";
    ASSERT_TRUE(p.send(request + "\r\n" + next));
    // A request on another connection, which opens after those bytes could be read: by its
    // answer, the server has seen them.
    EXPECT_EQ(http(port, "POST", "/mcp", modernHeaders(QStringLiteral("tools/list")),
                   modernBody(7, QStringLiteral("tools/list")))
                      .status,
              200);
    EXPECT_EQ(cancelled, 0);
    ASSERT_EQ(waiting.size(), 1);
    waiting.takeFirst().finish(ToolResult::text(QStringLiteral("done")));
    ASSERT_TRUE(p.waitFor(QString()));
    EXPECT_EQ(p.messages().at(p.find(QString())).value(QStringLiteral("id")).toInt(), 5);
    EXPECT_TRUE(p.waitForClose());
    EXPECT_EQ(cancelled, 0);
}

TEST_F(ModernHttpTest, ClosingTheStreamCancelsTheRequest)
{
    QJsonObject meta = modernMeta();
    meta.insert(QStringLiteral("progressToken"), 1);
    ModernPost p(port,
                 modernBody(5, QStringLiteral("tools/call"),
                            { { QStringLiteral("name"), QStringLiteral("wait") } }, meta),
                 modernHeaders(QStringLiteral("tools/call"), "wait"));
    ASSERT_TRUE(p.waitFor(QStringLiteral("notifications/progress")));
    p.close();
    EXPECT_TRUE(waitUntil([&] { return cancelled == 1; }));
    // Closing a plain POST's connection cancels it too, before anything was streamed.
    QTcpSocket plain;
    plain.connectToHost(QHostAddress::LocalHost, port);
    const QByteArray body = modernBody(6, QStringLiteral("tools/call"),
                                       { { QStringLiteral("name"), QStringLiteral("wait") } });
    QByteArray request =
            "POST /mcp HTTP/1.1\r\nContent-Length: " + QByteArray::number(body.size()) + "\r\n";
    for (const auto &h : modernHeaders(QStringLiteral("tools/call"), "wait"))
        request += h.first + ": " + h.second + "\r\n";
    plain.write(request + "\r\n" + body);
    ASSERT_TRUE(waitUntil([&] { return waiting.size() == 2; }));
    plain.abort();
    EXPECT_TRUE(waitUntil([&] { return cancelled == 2; }));
}

TEST_F(ModernHttpTest, RequestsWithoutASessionShareTheConcurrencyLimit)
{
    ServerLimits limits = server.limits();
    limits.maxConcurrentToolCalls = 1;
    server.setLimits(limits);
    const QByteArray body = modernBody(1, QStringLiteral("tools/call"),
                                       { { QStringLiteral("name"), QStringLiteral("wait") } });
    // Two clients, each on a connection of its own: one limit between them (decision 3).
    const ModernPost first(port, body, modernHeaders(QStringLiteral("tools/call"), "wait"));
    ASSERT_TRUE(waitUntil([&] { return waiting.size() == 1; }));
    const HttpResponse second =
            post(QStringLiteral("tools/call"),
                 { { QStringLiteral("name"), QStringLiteral("wait") } }, "wait");
    EXPECT_EQ(second.status, 200);
    EXPECT_TRUE(second.json()
                        .value(QStringLiteral("result"))
                        .toObject()
                        .value(QStringLiteral("isError"))
                        .toBool());
    EXPECT_EQ(waiting.size(), 1);
    waiting.takeFirst().finish(ToolResult::text(QStringLiteral("done")));
    ASSERT_TRUE(first.waitFor(QString()));
    // Once the first is answered, its place is free again.
    const ModernPost third(port, body, modernHeaders(QStringLiteral("tools/call"), "wait"));
    EXPECT_TRUE(waitUntil([&] { return waiting.size() == 1; }));
}

TEST_F(ModernHttpTest, AListenStreamsWhatItAskedForUntilTheServerCloses)
{
    const ModernPost listen(
            port,
            modernBody(9, QStringLiteral("subscriptions/listen"),
                       { { QStringLiteral("notifications"),
                           QJsonObject{ { QStringLiteral("toolsListChanged"), true } } } }),
            modernHeaders(QStringLiteral("subscriptions/listen")));
    ASSERT_TRUE(listen.waitFor(QStringLiteral("notifications/subscriptions/acknowledged")));
    EXPECT_EQ(listen.find(QStringLiteral("notifications/subscriptions/acknowledged")), 0);

    ToolDefinition def;
    def.name = QStringLiteral("added");
    server.addTool(def, [](const QJsonObject &) { return ToolResult::text("x"); });
    ASSERT_TRUE(listen.waitFor(QStringLiteral("notifications/tools/list_changed")));
    const QJsonObject changed =
            listen.messages().at(listen.find(QStringLiteral("notifications/tools/list_changed")));
    EXPECT_EQ(changed.value(QStringLiteral("params"))
                      .toObject()
                      .value(QStringLiteral("_meta"))
                      .toObject()
                      .value(kSubscriptionId)
                      .toInt(),
              9);

    // The server ends it with a result, and the connection with it.
    server.close();
    ASSERT_TRUE(listen.waitFor(QString()));
    EXPECT_EQ(listen.messages().at(listen.find(QString())).value(QStringLiteral("id")).toInt(), 9);
    EXPECT_TRUE(listen.waitForClose());
}

TEST_F(ModernHttpTest, EventsCanBePolledAndStreamed)
{
    // Design 0075, phase 2: the extension over HTTP.
    const HttpResponse list = post(QStringLiteral("events/list"));
    ASSERT_EQ(list.status, 200);
    EXPECT_FALSE(list.json()
                         .value(QStringLiteral("result"))
                         .toObject()
                         .value(QStringLiteral("events"))
                         .toArray()
                         .isEmpty());

    ModernPost stream(port,
                      modernBody(4, QStringLiteral("events/stream"),
                                 { { QStringLiteral("name"), QStringLiteral("orders") },
                                   { QStringLiteral("cursor"), QJsonValue::Null } }),
                      modernHeaders(QStringLiteral("events/stream")));
    ASSERT_TRUE(stream.waitFor(QStringLiteral("notifications/events/active")));
    source->emitEvent(LogLevel::Info, QStringLiteral("order 1"), { }, { });
    ASSERT_TRUE(stream.waitFor(QStringLiteral("notifications/events/event")));
    const QJsonObject event =
            stream.messages().at(stream.find(QStringLiteral("notifications/events/event")));
    const QJsonObject params = event.value(QStringLiteral("params")).toObject();
    EXPECT_EQ(params.value(QStringLiteral("_meta")).toObject().value(kSubscriptionId).toInt(), 4);

    // A poll from the stream's cursor finds nothing newer; from the start of it, the event.
    const HttpResponse poll =
            post(QStringLiteral("events/poll"),
                 { { QStringLiteral("name"), QStringLiteral("orders") },
                   { QStringLiteral("cursor"), params.value(QStringLiteral("cursor")) } });
    ASSERT_EQ(poll.status, 200);
    EXPECT_TRUE(poll.json()
                        .value(QStringLiteral("result"))
                        .toObject()
                        .value(QStringLiteral("events"))
                        .toArray()
                        .isEmpty());

    // Closing the stream's connection ends it (no notifications/cancelled over HTTP): with
    // room for one stream, the next one opens.
    ServerLimits limits = server.limits();
    limits.maxConcurrentToolCalls = 1;
    server.setLimits(limits);
    const QByteArray again = modernBody(5, QStringLiteral("events/stream"),
                                        { { QStringLiteral("name"), QStringLiteral("orders") },
                                          { QStringLiteral("cursor"), QJsonValue::Null } });
    const QJsonObject full =
            http(port, "POST", "/mcp", modernHeaders(QStringLiteral("events/stream")), again)
                    .json();
    EXPECT_EQ(errorCode(full), -32025);
    EXPECT_EQ(full.value(QStringLiteral("error")).toObject().value(QStringLiteral("message")),
              QStringLiteral("Too many open event streams over HTTP (1); close one"));
    stream.close();
    const ModernPost next(port, again, modernHeaders(QStringLiteral("events/stream")));
    EXPECT_TRUE(next.waitFor(QStringLiteral("notifications/events/active")));
}

TEST_F(ModernHttpTest, ALegacySessionIsUnchanged)
{
    HttpClient c(port);
    EXPECT_TRUE(c.initialize().contains(QStringLiteral("result")));
    const QJsonObject r = c.request(QStringLiteral("tools/list"));
    EXPECT_FALSE(
            r.value(QStringLiteral("result")).toObject().contains(QStringLiteral("resultType")));
    EXPECT_EQ(server.sessionCount(), 1);
}
