// A stall on purpose (design 0063): app_freeze answers first, then blocks the main thread,
// or an object's thread, for the time asked; the stalls events it causes say so.

#include <sonde/introspectiontools.h>
#include <sonde/objecttree.h>
#include <sonde/server.h>
#include <sonde/stalleventsource.h>

#include "testsupport.h"
#include "workerobject.h"

#include <QtCore/QElapsedTimer>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QPointer>
#include <QtCore/QThread>
#include <QtNetwork/QLocalSocket>

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <thread>

using namespace Sonde;
using namespace SondeTest;
using namespace std::chrono_literals;

namespace {

/// @brief The roots provider key the tests use.
QString provider()
{
    return QStringLiteral("test-freeze");
}

/// @brief Sends @p message as one line on @p socket and returns the response with @p id, or
///        an empty object. Blocking: for a thread with no event loop.
QJsonObject exchange(QLocalSocket &socket, const QJsonObject &message, int id)
{
    socket.write(QJsonDocument(message).toJson(QJsonDocument::Compact) + '\n');
    socket.flush();
    while (socket.state() == QLocalSocket::ConnectedState) {
        while (!socket.canReadLine()) {
            if (!socket.waitForReadyRead(10000))
                return { };
        }
        const QJsonObject o = QJsonDocument::fromJson(socket.readLine()).object();
        if (o.value(QStringLiteral("id")).toInt(-1) == id)
            return o;
    }
    return { };
}

/// @brief A JSON-RPC request.
QJsonObject request(int id, const QString &method, const QJsonObject &params)
{
    return { { QStringLiteral("jsonrpc"), QStringLiteral("2.0") },
             { QStringLiteral("id"), id },
             { QStringLiteral("method"), method },
             { QStringLiteral("params"), params } };
}

/// @brief A client on a thread of its own: so the answer's time is measured outside the
///        main thread, which the call blocks.
struct ThreadedCall
{
    std::atomic<bool> done{ false }; ///< The call has an answer, or failed.
    std::atomic<qint64> answeredAfterMs{ -1 }; ///< From sending the call to its answer.
    QString text; ///< The answer's text; read once done.
};

/// @brief Calls app_freeze with @p arguments on server @p name from another thread, while
///        this one runs its event loop; returns once that thread has its answer.
void callFromAnotherThread(const QString &name, const QJsonObject &arguments, ThreadedCall &call)
{
    std::thread client([&name, &arguments, &call] {
        QLocalSocket socket;
        socket.connectToServer(name);
        if (socket.waitForConnected(5000)) {
            exchange(socket,
                     request(1, QStringLiteral("initialize"),
                             { { QStringLiteral("protocolVersion"), QStringLiteral("2025-06-18") },
                               { QStringLiteral("capabilities"), QJsonObject() },
                               { QStringLiteral("clientInfo"),
                                 QJsonObject{
                                         { QStringLiteral("name"), QStringLiteral("t") },
                                         { QStringLiteral("version"), QStringLiteral("1") } } } }),
                     1);
            socket.write(R"({"jsonrpc":"2.0","method":"notifications/initialized"})"
                         "\n");
            QElapsedTimer timer;
            timer.start();
            const QJsonObject r =
                    exchange(socket,
                             request(2, QStringLiteral("tools/call"),
                                     { { QStringLiteral("name"), QStringLiteral("app_freeze") },
                                       { QStringLiteral("arguments"), arguments } }),
                             2);
            call.answeredAfterMs = timer.elapsed();
            call.text = resultText(r.value(QStringLiteral("result")).toObject());
        }
        call.done = true;
    });
    waitUntil([&call] { return call.done.load(); }, 20000);
    client.join();
}

/// @brief A server with the introspection tools (and with them the state tools), a stalls
///        source that reports a stall while it lasts from 600 ms, and a WorkerObject "frozen"
///        on a thread with an event loop.
class FreezeTest : public ::testing::Test
{
protected:
    /// @brief Installs the tools and the source, starts the thread, listens.
    void SetUp() override
    {
        installIntrospectionTools(server);
        stalls = new StallEventSource(300ms);
        stalls->setOngoingAfter(600ms);
        QObject::connect(stalls, &EventSource::eventOccurred, stalls,
                         [this](const Event &e) { events << e; });
        server.addEventSource(stalls);
        thread.setObjectName(QStringLiteral("frozen-thread"));
        thread.start();
        worker.moveToThread(&thread);
        const QPointer<QObject> exposed(&worker);
        ObjectTree::addRootsProvider(provider(), [exposed] {
            return exposed ? QObjectList{ exposed.data() } : QObjectList{ };
        });
        name = uniqueName(QStringLiteral("freeze"));
        ASSERT_TRUE(server.listenLocal(name));
        client = std::make_unique<LocalClient>(name);
        client->initialize();
    }

    /// @brief Unregisters the provider and stops the thread, once any freeze has ended.
    void TearDown() override
    {
        ObjectTree::addRootsProvider(provider(), [] { return QObjectList{ }; });
        thread.quit();
        thread.wait();
    }

    Server server; ///< Under test, in either threading mode.
    StallEventSource *stalls = nullptr; ///< Its stalls source (the server owns it).
    QList<Event> events; ///< The stall events reported.
    QThread thread; ///< Runs an event loop.
    WorkerObject worker{ QStringLiteral("frozen") }; ///< Lives on thread.
    QString name; ///< The local socket's name.
    std::unique_ptr<LocalClient> client; ///< Connected and initialized.
};

} // namespace

namespace {

/// @brief Every stall event so far, for a failure's message: what the stall said, and its data.
std::string describeEvents(const QList<Event> &events)
{
    std::string text;
    for (const Event &e : events) {
        text += e.message.toStdString() + " "
                + QJsonDocument(e.data).toJson(QJsonDocument::Compact).toStdString() + "\n";
    }
    return text.empty() ? "no stall events" : text;
}

} // namespace

TEST_F(FreezeTest, ItAnswersFirstThenFreezesTheMainThread)
{
    constexpr int kMs = 1500;
    ThreadedCall call;
    callFromAnotherThread(name, { { QStringLiteral("ms"), kMs } }, call);
    ASSERT_TRUE(call.text.startsWith(QStringLiteral("Freezing the main thread for 1500 ms")))
            << call.text.toStdString();
    // The answer came while the main thread was free, not after the freeze.
    EXPECT_LT(call.answeredAfterMs.load() * 3, kMs) << call.answeredAfterMs.load() << "\n"
                                                    << describeEvents(events);

    // The stall that ended is the freeze's: one that lasted about as long.
    const auto ended = [this] {
        return std::find_if(events.cbegin(), events.cend(), [](const Event &e) {
            return !e.data.value(QStringLiteral("ongoing")).toBool()
                    && e.data.value(QStringLiteral("blockedMs")).toInt() * 2 >= kMs;
        });
    };
    const auto ongoing = [this] {
        return std::find_if(events.cbegin(), events.cend(), [](const Event &e) {
            return e.data.value(QStringLiteral("ongoing")).toBool();
        });
    };
    // The event while it lasted comes from the sampler's thread, so this connection may get
    // it after the one that ends the stall.
    ASSERT_TRUE(waitUntil([&] { return ended() != events.cend() && ongoing() != events.cend(); },
                          10000))
            << describeEvents(events);
    const Event stall = *ended();
    EXPECT_EQ(stall.data.value(QStringLiteral("cause")).toString(), QStringLiteral("app_freeze"))
            << describeEvents(events);
    EXPECT_TRUE(stall.message.startsWith(QStringLiteral("app_freeze: The main thread was")))
            << stall.message.toStdString();
    // The event while it lasted says so too.
    EXPECT_EQ(ongoing()->data.value(QStringLiteral("cause")).toString(),
              QStringLiteral("app_freeze"));
}

TEST_F(FreezeTest, AStallOfItsOwnHasNoCause)
{
    // After a freeze, a block that app_freeze didn't cause isn't marked.
    ThreadedCall call;
    callFromAnotherThread(name, { { QStringLiteral("ms"), 500 } }, call);
    // The freeze's stall has ended (500 ms: too short for an event while it lasts).
    ASSERT_TRUE(waitUntil(
            [&] {
                return std::any_of(events.cbegin(), events.cend(), [](const Event &e) {
                    return e.data.value(QStringLiteral("cause")).toString() == u"app_freeze";
                });
            },
            10000));
    events.clear(); // an event while it lasted may still come, if it ran late: not one that ended
    QThread::msleep(800);
    // The stall that ended is this block's (blockedMs is the time since the last 100 ms tick,
    // less the tick).
    const auto own = [this] {
        return std::find_if(events.cbegin(), events.cend(), [](const Event &e) {
            return !e.data.value(QStringLiteral("ongoing")).toBool()
                    && e.data.value(QStringLiteral("blockedMs")).toInt() >= 700;
        });
    };
    ASSERT_TRUE(waitUntil([&] { return own() != events.cend(); }, 10000));
    EXPECT_FALSE(own()->data.contains(QStringLiteral("cause"))) << own()->message.toStdString();
}

TEST_F(FreezeTest, AnObjectsThreadIsFrozen)
{
    constexpr int kMs = 600;
    const QString said =
            client->callToolText(QStringLiteral("app_freeze"),
                                 { { QStringLiteral("ms"), kMs },
                                   { QStringLiteral("object"), QStringLiteral("frozen") } });
    EXPECT_TRUE(said.startsWith(QStringLiteral("Freezing thread frozen-thread for 600 ms")))
            << said.toStdString();
    // Something posted to that thread now waits for the freeze to end.
    QElapsedTimer timer;
    timer.start();
    std::atomic<bool> ran{ false };
    QMetaObject::invokeMethod(&worker, [&ran] { ran = true; }, Qt::QueuedConnection);
    ASSERT_TRUE(waitUntil([&] { return ran.load(); }, 5000));
    EXPECT_GE(timer.elapsed() * 2, kMs) << timer.elapsed();
    // The main thread wasn't.
    EXPECT_TRUE(std::none_of(events.cbegin(), events.cend(), [](const Event &e) {
        return e.data.contains(QStringLiteral("cause"));
    }));
}

TEST_F(FreezeTest, BadArgumentsAreRefused)
{
    for (const QJsonObject &args :
         { QJsonObject{ { QStringLiteral("ms"), 0 } },
           QJsonObject{ { QStringLiteral("ms"), 60001 } },
           QJsonObject{ { QStringLiteral("ms"), QStringLiteral("100") } } }) {
        const QJsonObject r = client->callTool(QStringLiteral("app_freeze"), args);
        EXPECT_TRUE(r.value(QStringLiteral("isError")).toBool())
                << QJsonDocument(args).toJson().toStdString();
    }
    const QJsonObject r =
            client->callTool(QStringLiteral("app_freeze"),
                             { { QStringLiteral("ms"), 100 },
                               { QStringLiteral("object"), QStringLiteral("nonesuch") } });
    EXPECT_TRUE(r.value(QStringLiteral("isError")).toBool());
    EXPECT_TRUE(resultText(r).contains(QStringLiteral("nonesuch"))) << resultText(r).toStdString();
}
