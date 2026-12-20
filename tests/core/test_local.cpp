// Local socket transport specifics.

#include <sonde/server.h>

#include "localname_p.h"
#include "testsupport.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QProcess>
#include <QtNetwork/QLocalServer>

#include <algorithm>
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

namespace {

/// @brief Warnings seen by warningsHandler().
QStringList &warnings()
{
    static QStringList list;
    return list;
}

/// @brief Message handler that records warnings in warnings().
void warningsHandler(QtMsgType type, const QMessageLogContext & /*unused*/, const QString &msg)
{
    if (type == QtWarningMsg)
        warnings() << msg;
}

} // namespace

TEST(LocalTransport, ARefusedNameSaysWhoHoldsIt)
{
    // Design 0105: the warning names the holder, and a record beside the socket says which
    // copy couldn't listen, until a copy listens on the name again.
    const QString n = uniqueName(QStringLiteral("held"));
    const qint64 self = QCoreApplication::applicationPid();
    auto a = std::make_unique<Server>();
    ASSERT_TRUE(a->listenLocal(n));
    warnings().clear();
    const QtMessageHandler original = qInstallMessageHandler(warningsHandler);
    Server b;
    const bool listened = b.listenLocal(n);
    qInstallMessageHandler(original);
    EXPECT_FALSE(listened);
    ASSERT_EQ(warnings().size(), 1) << warnings().join(u'\n').toStdString();
    EXPECT_TRUE(warnings().at(0).contains(
            QStringLiteral("is in use by another process: pid %1").arg(self)))
            << warnings().at(0).toStdString();

    const auto refusal = LocalName::readRefusal(n);
    ASSERT_TRUE(refusal.has_value());
    EXPECT_EQ(refusal->pid, self);
    EXPECT_EQ(refusal->holder, self); // the holder is this process too, here
    EXPECT_LE(refusal->at.secsTo(QDateTime::currentDateTimeUtc()), 60);
#ifdef Q_OS_UNIX
    EXPECT_EQ(QFile(LocalName::recordPath(n)).permissions()
                      & (QFileDevice::ReadGroup | QFileDevice::ReadOther),
              QFileDevice::Permissions());
#endif

    a.reset();
    ASSERT_TRUE(b.listenLocal(n));
    EXPECT_FALSE(QFile::exists(LocalName::recordPath(n)));
}

#if !defined(Q_OS_WIN)
namespace {

/// @brief Whether listeners() names @p n, held by this process.
bool listedHere(const QString &n)
{
    const QList<LocalName::Listener> all = LocalName::listeners();
    return std::any_of(all.cbegin(), all.cend(), [&n](const LocalName::Listener &l) {
        return l.name == n && l.pid == QCoreApplication::applicationPid();
    });
}

/// @brief Where a socket named @p n is: in the temporary directory, as Qt puts it.
QString socketPath(const QString &n)
{
    return QDir::tempPath() + u'/' + n;
}

} // namespace

TEST(LocalTransport, ASocketIsMarkedAsSondesWhileItListens)
{
    // Design 0136: a record beside the socket lets `sonde` tell Sonde's from other programs'.
    const QString n = uniqueName(QStringLiteral("marked"));
    {
        Server server;
        ASSERT_TRUE(server.listenLocal(n));
        EXPECT_EQ(LocalName::markedPid(socketPath(n)), QCoreApplication::applicationPid());
        EXPECT_EQ(QFile(LocalName::markerPath(socketPath(n))).permissions()
                          & (QFileDevice::ReadGroup | QFileDevice::ReadOther),
                  QFileDevice::Permissions());
        EXPECT_TRUE(listedHere(n));
        server.close();
        EXPECT_FALSE(QFile::exists(LocalName::markerPath(socketPath(n))));
    }
    EXPECT_FALSE(listedHere(n));
}

TEST(LocalTransport, AnotherProgramsSocketIsNotListed)
{
    // A socket without Sonde's record is another program's: it isn't named.
    const QString n = uniqueName(QStringLiteral("unmarked"));
    QLocalServer other;
    other.setSocketOptions(QLocalServer::UserAccessOption);
    ASSERT_TRUE(other.listen(n));
    EXPECT_FALSE(listedHere(n));
    // Nor is one whose record names another process than the one listening on it.
    LocalName::writeMarker(socketPath(n), QCoreApplication::applicationPid() + 100000);
    EXPECT_FALSE(listedHere(n));
    QFile::remove(LocalName::markerPath(socketPath(n)));
}
#endif

TEST(LocalTransport, ARefusalFromACopyThatEndedIsIgnored)
{
    // A record outlives a copy that was killed: readers trust it only while that copy runs.
    QProcess child;
    child.start(QCoreApplication::applicationFilePath(), { QStringLiteral("--gtest_list_tests") });
    ASSERT_TRUE(child.waitForStarted(30000));
    const qint64 ended = child.processId();
    ASSERT_TRUE(child.waitForFinished(30000));
    const QString n = uniqueName(QStringLiteral("ended"));
    LocalName::writeRefusal(n, ended, QCoreApplication::applicationPid());
    ASSERT_TRUE(QFile::exists(LocalName::recordPath(n)));
    EXPECT_FALSE(LocalName::readRefusal(n).has_value());
    LocalName::writeRefusal(n, QCoreApplication::applicationPid(), ended);
    EXPECT_TRUE(LocalName::readRefusal(n).has_value());
    QFile::remove(LocalName::recordPath(n));
}

TEST(LocalTransport, ARefusalIsNotWrittenThroughALink)
{
#ifdef Q_OS_UNIX
    // A link planted where the record goes must not make the application write to its
    // target: the record replaces the link instead.
    const QString n = uniqueName(QStringLiteral("link"));
    const QString target = QDir::temp().filePath(uniqueName(QStringLiteral("target")));
    {
        QFile f(target);
        ASSERT_TRUE(f.open(QIODevice::WriteOnly));
        f.write("keep");
    }
    const QString record = LocalName::recordPath(n);
    ASSERT_TRUE(QFile::link(target, record));
    LocalName::writeRefusal(n, QCoreApplication::applicationPid(), -1);
    QFile f(target);
    ASSERT_TRUE(f.open(QIODevice::ReadOnly));
    EXPECT_EQ(f.readAll(), QByteArray("keep"));
    EXPECT_FALSE(QFileInfo(record).isSymLink());
    EXPECT_TRUE(LocalName::readRefusal(n).has_value());
    QFile::remove(record);
    QFile::remove(target);
#else
    GTEST_SKIP() << "links in the temporary directory are a POSIX concern";
#endif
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
