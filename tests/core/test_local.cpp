// Local socket transport specifics.

#include <sonde/server.h>

#include "testsupport.h"

#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtNetwork/QLocalServer>

#include <memory>

#include <gtest/gtest.h>

using namespace Sonde;
using namespace SondeTest;

TEST(LocalTransport, NameInUseByLiveServer)
{
    const QString n = uniqueName(QStringLiteral("busy"));
    Server a;
    ASSERT_TRUE(a.listenLocal(n));
    Server b;
    EXPECT_FALSE(b.listenLocal(n));
    EXPECT_FALSE(b.isListeningLocal());
}

TEST(LocalTransport, StaleSocketFileIsReplaced)
{
#ifdef Q_OS_UNIX
    const QString n = uniqueName(QStringLiteral("stale"));
    const QString path = QDir::temp().filePath(n);
    {
        QFile f(path);
        ASSERT_TRUE(f.open(QIODevice::WriteOnly));
    }
    Server s;
    EXPECT_TRUE(s.listenLocal(n));
    const LocalClient c(n);
    EXPECT_TRUE(c.isConnected());
#else
    GTEST_SKIP() << "Unix domain sockets only";
#endif
}

TEST(LocalTransport, InvalidNameFails)
{
    Server s;
    EXPECT_FALSE(s.listenLocal(QString()));
}

TEST(LocalTransport, MessagesSplitAcrossWrites)
{
    const QString n = uniqueName(QStringLiteral("split"));
    Server s;
    ASSERT_TRUE(s.listenLocal(n));
    LocalClient c(n);
    c.sendRaw(R"({"jsonrpc":"2.0","id":1,)");
    spin(50);
    c.sendRaw(R"("method":"ping"})"
              "\n"
              R"({"jsonrpc":"2.0","id":2,"method":"ping"})"
              "\n");
    EXPECT_TRUE(c.waitForResponse(1).contains(QStringLiteral("result")));
    EXPECT_TRUE(c.waitForResponse(2).contains(QStringLiteral("result")));
}

TEST(LocalTransport, ResponseCarryingAMethodIsIgnored)
{
    // Found by fuzz_jsonrpc: a message with "id", "method" and "result" is a
    // response to the transport (no reply expected) but was dispatched as a
    // request, which called an empty reply function and terminated the app.
    const QString n = uniqueName(QStringLiteral("respmethod"));
    Server s;
    ASSERT_TRUE(s.listenLocal(n));
    LocalClient c(n);
    c.sendRaw(R"({"jsonrpc":"2.0","id":8,"method":"ping","result":{}})"
              "\n"
              R"({"jsonrpc":"2.0","id":9,"method":"tools/call","error":{}})"
              "\n"
              R"({"jsonrpc":"2.0","id":10,"method":"ping"})"
              "\n");
    EXPECT_TRUE(c.waitForResponse(10).contains(QStringLiteral("result")));
}

TEST(LocalTransport, ServerClosesClientsOnClose)
{
    const QString n = uniqueName(QStringLiteral("close"));
    Server s;
    ASSERT_TRUE(s.listenLocal(n));
    LocalClient c(n);
    c.initialize();
    EXPECT_TRUE(waitUntil([&] { return s.sessionCount() == 1; }));
    s.close();
    EXPECT_TRUE(waitUntil([&] { return !c.isConnected(); }));
}

TEST(LocalTransport, ALineIsHandledOnceWhenAToolRunsAnEventLoop)
{
    // A tool that runs an event loop (a modal dialog, say): what arrives
    // meanwhile is handled in that loop, and the tool's own line only once.
    const QString n = uniqueName(QStringLiteral("nested"));
    Server s;
    int nestCalls = 0;
    int countCalls = 0;
    bool countedInside = false; // "count" ran while "nest" was still running
    std::unique_ptr<LocalClient> c;
    ToolDefinition count;
    count.name = QStringLiteral("count");
    s.addTool(count, [&](const QJsonObject &) {
        ++countCalls;
        return ToolResult::text(QStringLiteral("counted"));
    });
    ToolDefinition nest;
    nest.name = QStringLiteral("nest");
    s.addTool(nest, [&](const QJsonObject &) {
        if (++nestCalls == 1) {
            c->sendRequest(QStringLiteral("tools/call"),
                           { { QStringLiteral("name"), QStringLiteral("count") } });
            countedInside = waitUntil([&] { return countCalls > 0; });
        }
        return ToolResult::text(QStringLiteral("nested"));
    });
    ASSERT_TRUE(s.listenLocal(n));
    c = std::make_unique<LocalClient>(n);
    c->initialize();
    EXPECT_EQ(c->callToolText(QStringLiteral("nest")), QStringLiteral("nested"));
    EXPECT_TRUE(countedInside);
    EXPECT_EQ(nestCalls, 1);
    EXPECT_EQ(countCalls, 1);
}
