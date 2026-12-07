// Letting clients in (design 0033): initialize first, the application's approval,
// what is known about a client, and the list of sessions.

#include <sonde/server.h>

#include "testsupport.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QFileInfo>
#include <QtNetwork/QTcpSocket>

#include <gtest/gtest.h>

#include <chrono>

using namespace Sonde;
using namespace SondeTest;
using namespace std::chrono_literals;

namespace {

/// @brief A server on a unique local socket, with one tool and the requests its approval
///        was asked.
class SessionsTest : public ::testing::Test
{
protected:
    /// @brief Adds a tool and starts listening.
    void SetUp() override
    {
        ToolDefinition def;
        def.name = QStringLiteral("echo");
        server.addTool(def, [](const QJsonObject &) { return ToolResult::text("hi"); });
        name = uniqueName(QStringLiteral("sessions"));
        ASSERT_TRUE(server.listenLocal(name));
    }

    /// @brief Collects each request the approval is asked, without answering it.
    void collectRequests()
    {
        server.setSessionApproval([this](const SessionRequest &r) { requests << r; });
    }

    /// @brief An initialize request's parameters, as a client sends them.
    static QJsonObject initializeParams()
    {
        return { { QStringLiteral("protocolVersion"), QStringLiteral("2025-06-18") },
                 { QStringLiteral("capabilities"), QJsonObject() },
                 { QStringLiteral("clientInfo"),
                   QJsonObject{ { QStringLiteral("name"), QStringLiteral("gtest") },
                                { QStringLiteral("version"), QStringLiteral("1.2") } } } };
    }

    /// @brief The JSON-RPC error code of @p response (0 if it isn't an error).
    static int errorCode(const QJsonObject &response)
    {
        return response.value(QStringLiteral("error"))
                .toObject()
                .value(QStringLiteral("code"))
                .toInt();
    }

    /// @brief The JSON-RPC error message of @p response.
    static QString errorMessage(const QJsonObject &response)
    {
        return response.value(QStringLiteral("error"))
                .toObject()
                .value(QStringLiteral("message"))
                .toString();
    }

    Server server; ///< The server under test.
    QString name; ///< Its socket name.
    QList<SessionRequest> requests; ///< What its approval was asked.
};

} // namespace

TEST_F(SessionsTest, RequestsBeforeInitializeAreRefused)
{
    LocalClient c(name);
    ASSERT_TRUE(c.isConnected());
    const QJsonObject list = c.request(QStringLiteral("tools/list"));
    EXPECT_EQ(errorCode(list), -32002);
    EXPECT_TRUE(errorMessage(list).contains(QStringLiteral("initialize first")));
    EXPECT_TRUE(c.request(QStringLiteral("ping")).contains(QStringLiteral("result")));
    c.initialize();
    EXPECT_TRUE(c.request(QStringLiteral("tools/list")).contains(QStringLiteral("result")));
}

TEST_F(SessionsTest, WithoutAnApprovalEveryClientIsLetIn)
{
    int started = 0;
    QObject::connect(&server, &Server::sessionStarted, [&] { ++started; });
    LocalClient c(name);
    EXPECT_TRUE(c.initialize().contains(QStringLiteral("result")));
    EXPECT_TRUE(waitUntil([&] { return started == 1; }));
}

TEST_F(SessionsTest, AnApprovedClientIsLetIn)
{
    collectRequests();
    int started = 0;
    QObject::connect(&server, &Server::sessionStarted, [&] { ++started; });
    LocalClient c(name);
    const int init = c.sendRequest(QStringLiteral("initialize"), initializeParams());
    ASSERT_TRUE(waitUntil([&] { return requests.size() == 1; }));
    const SessionRequest request = requests.constFirst();
    EXPECT_EQ(request.clientName(), QStringLiteral("gtest"));
    EXPECT_EQ(request.clientVersion(), QStringLiteral("1.2"));
    EXPECT_EQ(request.transport(), QStringLiteral("local"));
    EXPECT_FALSE(request.isAnswered());

    // While it waits, only ping is answered.
    EXPECT_TRUE(c.request(QStringLiteral("ping")).contains(QStringLiteral("result")));
    const QJsonObject early = c.request(QStringLiteral("tools/list"));
    EXPECT_EQ(errorCode(early), -32002);
    EXPECT_TRUE(errorMessage(early).contains(QStringLiteral("approved")))
            << errorMessage(early).toStdString();
    EXPECT_EQ(started, 0);
    EXPECT_TRUE(server.sessions().isEmpty());

    request.approve();
    EXPECT_TRUE(request.isAnswered());
    EXPECT_TRUE(c.waitForResponse(init).contains(QStringLiteral("result")));
    EXPECT_TRUE(waitUntil([&] { return started == 1; }));
    EXPECT_TRUE(c.request(QStringLiteral("tools/list")).contains(QStringLiteral("result")));
    request.deny(); // too late: nothing happens
    EXPECT_TRUE(c.request(QStringLiteral("ping")).contains(QStringLiteral("result")));
}

TEST_F(SessionsTest, ARefusedClientGetsTheReasonAndIsDisconnected)
{
    collectRequests();
    int started = 0;
    int ended = 0;
    QObject::connect(&server, &Server::sessionStarted, [&] { ++started; });
    QObject::connect(&server, &Server::sessionEnded, [&] { ++ended; });
    LocalClient c(name);
    const int init = c.sendRequest(QStringLiteral("initialize"), initializeParams());
    ASSERT_TRUE(waitUntil([&] { return requests.size() == 1; }));
    requests.constFirst().deny(QStringLiteral("Not today"));
    const QJsonObject response = c.waitForResponse(init);
    EXPECT_EQ(errorCode(response), -32002);
    EXPECT_EQ(errorMessage(response), QStringLiteral("Not today"));
    EXPECT_TRUE(waitUntil([&] { return c.socket().state() == QLocalSocket::UnconnectedState; }));
    EXPECT_TRUE(waitUntil([&] { return server.sessionCount() == 0; }));
    spin(50);
    EXPECT_EQ(started, 0);
    EXPECT_EQ(ended, 0); // it never started
}

TEST_F(SessionsTest, TheDefaultReasonSaysTheUserRefused)
{
    server.setSessionApproval([](const SessionRequest &r) { r.deny(); });
    LocalClient c(name);
    const QJsonObject response = c.request(QStringLiteral("initialize"), initializeParams());
    EXPECT_EQ(errorMessage(response), QStringLiteral("The user refused this client"));
}

TEST_F(SessionsTest, NoAnswerInTimeRefusesTheClient)
{
    ServerLimits limits;
    limits.approvalTimeout = 200ms;
    server.setLimits(limits);
    bool cancelled = false;
    // The handler goes on as the request arrives: one added later, once the timeout has
    // answered it, would never run.
    server.setSessionApproval([&](const SessionRequest &r) {
        r.onCancelled([&] { cancelled = true; });
        requests << r;
    });
    LocalClient c(name);
    const int init = c.sendRequest(QStringLiteral("initialize"), initializeParams());
    ASSERT_TRUE(waitUntil([&] { return requests.size() == 1; }));
    const QJsonObject response = c.waitForResponse(init);
    EXPECT_TRUE(errorMessage(response).contains(QStringLiteral("didn't answer within")))
            << errorMessage(response).toStdString();
    EXPECT_TRUE(waitUntil([&] { return cancelled; }));
    EXPECT_TRUE(requests.constFirst().isAnswered());
}

TEST_F(SessionsTest, ATimeoutOfZeroWaitsForTheAnswer)
{
    ServerLimits limits;
    limits.approvalTimeout = 0ms; // no limit, as guiResponseTimeout's 0
    server.setLimits(limits);
    collectRequests();
    LocalClient c(name);
    const int init = c.sendRequest(QStringLiteral("initialize"), initializeParams());
    ASSERT_TRUE(waitUntil([&] { return requests.size() == 1; }));
    spin(200);
    EXPECT_FALSE(requests.constFirst().isAnswered());
    requests.constFirst().approve();
    EXPECT_TRUE(c.waitForResponse(init).contains(QStringLiteral("result")));
}

TEST_F(SessionsTest, AClientThatGoesAwayCancelsTheRequest)
{
    collectRequests();
    bool cancelled = false;
    {
        LocalClient c(name);
        c.sendRequest(QStringLiteral("initialize"), initializeParams());
        ASSERT_TRUE(waitUntil([&] { return requests.size() == 1; }));
        requests.constFirst().onCancelled([&] { cancelled = true; });
    }
    EXPECT_TRUE(waitUntil([&] { return cancelled; }));
    EXPECT_TRUE(requests.constFirst().isAnswered());
    requests.constFirst().approve(); // too late: nothing happens
    EXPECT_EQ(server.sessionCount(), 0);
}

TEST_F(SessionsTest, TheLocalPeerIsTheConnectingProcess)
{
    collectRequests();
    LocalClient c(name);
    c.sendRequest(QStringLiteral("initialize"), initializeParams());
    ASSERT_TRUE(waitUntil([&] { return requests.size() == 1; }));
    const SessionPeer peer = requests.constFirst().peer();
    requests.constFirst().approve();
#if defined(Q_OS_LINUX) || defined(Q_OS_MACOS) || defined(Q_OS_WIN)
    // The client is this test process.
    EXPECT_EQ(peer.pid, QCoreApplication::applicationPid());
    EXPECT_EQ(QFileInfo(peer.executable).canonicalFilePath(),
              QFileInfo(QCoreApplication::applicationFilePath()).canonicalFilePath());
    EXPECT_GT(peer.parentPid, 0);
    EXPECT_FALSE(peer.parentExecutable.isEmpty());
#endif
    EXPECT_TRUE(peer.address.isNull());
}

TEST_F(SessionsTest, SessionsListsTheClientsLetInAndEndSessionDisconnects)
{
    int ended = 0;
    QObject::connect(&server, &Server::sessionEnded, [&] { ++ended; });
    LocalClient first(name);
    first.initialize();
    LocalClient second(name);
    second.initialize();
    const LocalClient waiting(name); // not initialized: not listed
    ASSERT_TRUE(waitUntil([&] { return server.sessionCount() == 3; }));

    const QList<SessionInfo> list = server.sessions();
    ASSERT_EQ(list.size(), 2);
    EXPECT_EQ(list.at(0).transport, QStringLiteral("local"));
    EXPECT_EQ(list.at(0).clientInfo.value(QStringLiteral("name")).toString(),
              QStringLiteral("gtest"));
    EXPECT_TRUE(list.at(0).started.isValid());
    EXPECT_LE(list.at(0).started, list.at(1).started);
    EXPECT_EQ(list.at(0).peer.pid, QCoreApplication::applicationPid());

    EXPECT_TRUE(server.endSession(list.at(0).id));
    EXPECT_FALSE(server.endSession(QStringLiteral("no-such-session")));
    EXPECT_TRUE(waitUntil([&] { return ended == 1; }));
    EXPECT_TRUE(waitUntil([&] {
        return first.socket().state() == QLocalSocket::UnconnectedState
                || second.socket().state() == QLocalSocket::UnconnectedState;
    }));
    EXPECT_EQ(server.sessions().size(), 1);
}

TEST(SessionsHttp, ApprovalWorksOverHttpAndKnowsTheAddress)
{
    Server server;
    ASSERT_TRUE(server.listenHttp());
    QList<SessionRequest> requests;
    server.setSessionApproval([&](const SessionRequest &r) {
        requests << r;
        if (requests.size() == 1) {
            r.approve();
        } else {
            r.deny(QStringLiteral("Only one"));
        }
    });

    HttpClient allowed(server.httpPort());
    EXPECT_TRUE(allowed.initialize().contains(QStringLiteral("result")));
    ASSERT_EQ(requests.size(), 1);
    EXPECT_EQ(requests.at(0).transport(), QStringLiteral("http"));
    EXPECT_TRUE(requests.at(0).peer().address.isLoopback());
    EXPECT_EQ(requests.at(0).peer().pid, -1);

    HttpClient refused(server.httpPort());
    const QJsonObject response = refused.initialize();
    EXPECT_EQ(response.value(QStringLiteral("error"))
                      .toObject()
                      .value(QStringLiteral("message"))
                      .toString(),
              QStringLiteral("Only one"));
    EXPECT_TRUE(waitUntil([&] { return server.sessionCount() == 1; }));
    EXPECT_EQ(server.sessions().size(), 1);
}

TEST(SessionsHttp, AClientThatHangsUpWhileWaitingIsNotLetInLater)
{
    Server server;
    ASSERT_TRUE(server.listenHttp());
    QList<SessionRequest> requests;
    server.setSessionApproval([&](const SessionRequest &r) { requests << r; });
    bool cancelled = false;

    QTcpSocket socket;
    socket.connectToHost(QHostAddress::LocalHost, server.httpPort());
    ASSERT_TRUE(socket.waitForConnected(3000));
    const QByteArray body =
            QJsonDocument(
                    QJsonObject{
                            { QStringLiteral("jsonrpc"), QStringLiteral("2.0") },
                            { QStringLiteral("id"), 1 },
                            { QStringLiteral("method"), QStringLiteral("initialize") },
                            { QStringLiteral("params"),
                              QJsonObject{ { QStringLiteral("protocolVersion"),
                                             QStringLiteral("2025-06-18") },
                                           { QStringLiteral("capabilities"), QJsonObject() },
                                           { QStringLiteral("clientInfo"),
                                             QJsonObject{ { QStringLiteral("name"),
                                                            QStringLiteral("gtest") } } } } } })
                    .toJson(QJsonDocument::Compact);
    socket.write("POST /mcp HTTP/1.1\r\nHost: localhost\r\nContent-Type: application/json\r\n"
                 "Accept: application/json, text/event-stream\r\nContent-Length: "
                 + QByteArray::number(body.size()) + "\r\n\r\n" + body);
    ASSERT_TRUE(waitUntil([&] { return requests.size() == 1; }));
    requests.constFirst().onCancelled([&] { cancelled = true; });

    socket.abort(); // the client gives up
    EXPECT_TRUE(waitUntil([&] { return cancelled; }));
    EXPECT_TRUE(waitUntil([&] { return server.sessionCount() == 0; }));
    requests.constFirst().approve(); // too late: nothing happens
    spin(50);
    EXPECT_TRUE(server.sessions().isEmpty());
}
