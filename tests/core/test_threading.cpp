// WorkerThread mode: the transports and sessions on a worker thread (design 0015, phase 3).

#include <sonde/eventsource.h>
#include <sonde/introspectiontools.h>
#include <sonde/logeventsource.h>
#include <sonde/server.h>
#include <sonde/stalleventsource.h>

#include "testsupport.h"

#include <QtCore/QJsonDocument>
#include <QtCore/QSemaphore>
#include <QtCore/QThread>
#include <QtCore/QThreadPool>
#include <QtCore/QTimer>
#include <QtNetwork/QLocalSocket>

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <thread>

using namespace Sonde;
using namespace SondeTest;

namespace {

/// @brief A blocking local-socket client for use on a thread of its own, so it
///        keeps working while the main thread is blocked.
class ThreadClient
{
public:
    /// @brief Connects to @p name (call on the thread that uses the client).
    explicit ThreadClient(const QString &name)
    {
        m_socket.connectToServer(name);
        m_socket.waitForConnected(3000);
    }

    /// @brief Sends a request and waits up to @p timeoutMs for its response.
    QJsonObject request(int id, const QString &method, const QJsonObject &params = { },
                        int timeoutMs = 3000)
    {
        send(id, method, params);
        return wait(id, timeoutMs);
    }

    /// @brief Sends a request without waiting for its response.
    void send(int id, const QString &method, const QJsonObject &params = { })
    {
        const QJsonObject message{ { QStringLiteral("jsonrpc"), QStringLiteral("2.0") },
                                   { QStringLiteral("id"), id },
                                   { QStringLiteral("method"), method },
                                   { QStringLiteral("params"), params } };
        m_socket.write(QJsonDocument(message).toJson(QJsonDocument::Compact) + '\n');
        m_socket.waitForBytesWritten(1000);
    }

    /// @brief Waits up to @p timeoutMs for the response to request @p id, without sending.
    QJsonObject wait(int id, int timeoutMs = 3000)
    {
        QElapsedTimer t;
        t.start();
        while (t.elapsed() < timeoutMs) {
            while (m_socket.canReadLine()) {
                const QJsonObject r = QJsonDocument::fromJson(m_socket.readLine()).object();
                if (r.value(QStringLiteral("id")).toInt() == id)
                    return r;
                m_others << r;
            }
            m_socket.waitForReadyRead(50);
        }
        return { };
    }

    /// @brief What arrived while waiting that wasn't the response waited for: notifications.
    const QList<QJsonObject> &others() const { return m_others; }

private:
    QLocalSocket m_socket; ///< Connection to the server.
    QList<QJsonObject> m_others; ///< Messages that weren't the response waited for.
};

/// @brief initialize params.
QJsonObject initializeParams()
{
    return { { QStringLiteral("protocolVersion"), QStringLiteral("2025-06-18") },
             { QStringLiteral("capabilities"), QJsonObject() },
             { QStringLiteral("clientInfo"),
               QJsonObject{ { QStringLiteral("name"), QStringLiteral("t") },
                            { QStringLiteral("version"), QStringLiteral("1") } } } };
}

/// @brief Runs @p body on a thread with an initialized ThreadClient while the main thread is
///        blocked, then runs the main thread's event loop until the body is done.
///
/// The block lasts until the body returns or sets its @c unblock argument, so it covers
/// whatever the body waits for however slow the machine is; at most 10 s, so that a call
/// that needs the main thread fails rather than hangs.
/// @return Whether the body returned or set @c unblock while the main thread was still blocked.
bool whileBlocked(const QString &name,
                  const std::function<void(ThreadClient &, std::atomic<bool> &unblock)> &body)
{
    std::atomic<bool> unblock = false;
    std::atomic<bool> done = false;
    std::thread client([&] {
        ThreadClient c(name);
        c.request(1, QStringLiteral("initialize"), initializeParams());
        body(c, unblock);
        unblock = true;
        done = true;
    });
    QElapsedTimer t;
    t.start();
    while (!unblock && t.elapsed() < 10000)
        QThread::msleep(5); // blocked: no event loop
    const bool inTime = unblock;
    while (!done)
        spin(20);
    client.join();
    return inTime;
}

/// @brief Calls app_status over @p c until @p until holds of its fields, for at most 5 s.
/// @param id The id of the first request; the next free id afterwards.
/// @return The last fields read.
QJsonObject statusUntil(ThreadClient &c, int &id,
                        const std::function<bool(const QJsonObject &)> &until)
{
    QElapsedTimer t;
    t.start();
    QJsonObject fields;
    do {
        fields = c.request(id++, QStringLiteral("tools/call"),
                           { { QStringLiteral("name"), QStringLiteral("app_status") } })
                         .value(QStringLiteral("result"))
                         .toObject()
                         .value(QStringLiteral("structuredContent"))
                         .toObject();
        if (until(fields))
            break;
        QThread::msleep(10);
    } while (t.elapsed() < 5000);
    return fields;
}

/// @brief Whether app_status's @p fields show a call waiting for the main thread to start it.
bool aCallIsWaiting(const QJsonObject &fields)
{
    return fields.value(QStringLiteral("callsWaitingToStart")).toInt() == 1;
}

} // namespace

TEST(Threading, ModeIsChosenWhenTheServerIsCreated)
{
    Server s(ServerThreading::WorkerThread);
    EXPECT_EQ(s.threading(), ServerThreading::WorkerThread);
    ASSERT_TRUE(s.listenLocal(uniqueName(QStringLiteral("mode"))));
    EXPECT_EQ(s.threading(), ServerThreading::WorkerThread);
    EXPECT_TRUE(s.isListeningLocal());
    EXPECT_FALSE(s.localServerName().isEmpty());
}

TEST(Threading, AnExplicitModeOverridesTheEnvironment)
{
    qputenv("SONDE_THREADED", "1");
    const Server fromEnvironment;
    const Server explicitly(ServerThreading::ServerThread);
    qunsetenv("SONDE_THREADED");
    const Server unset;
    EXPECT_EQ(fromEnvironment.threading(), ServerThreading::WorkerThread);
    EXPECT_EQ(explicitly.threading(), ServerThreading::ServerThread);
    EXPECT_EQ(unset.threading(), ServerThreading::ServerThread);
}

TEST(Threading, TheProtocolAnswersWhileTheMainThreadIsBlocked)
{
    Server s(ServerThreading::WorkerThread);
    const QString name = uniqueName(QStringLiteral("blocked"));
    ASSERT_TRUE(s.listenLocal(name));

    bool ping = false;
    bool list = false;
    const bool duringTheBlock = whileBlocked(name, [&](ThreadClient &c, std::atomic<bool> &) {
        ping = c.request(2, QStringLiteral("ping")).contains(QStringLiteral("result"));
        list = c.request(3, QStringLiteral("tools/list")).contains(QStringLiteral("result"));
    });
    EXPECT_TRUE(ping);
    EXPECT_TRUE(list);
    EXPECT_TRUE(duringTheBlock);
}

TEST(Threading, HandlersReadersAndSignalsRunOnTheMainThread)
{
    Server s(ServerThreading::WorkerThread);
    QThread *mainThread = QThread::currentThread();
    QThread *toolThread = nullptr;
    QThread *readerThread = nullptr;
    QThread *signalThread = nullptr;
    ToolDefinition def;
    def.name = QStringLiteral("where");
    s.addTool(def, [&](const QJsonObject &) {
        toolThread = QThread::currentThread();
        return ToolResult::text(QStringLiteral("here"));
    });
    ResourceDefinition res;
    res.uri = QStringLiteral("test://where");
    res.name = QStringLiteral("where");
    s.addResource(res, [&](const QString &) {
        readerThread = QThread::currentThread();
        return ResourceContents::fromText(QStringLiteral("read"));
    });
    QObject::connect(&s, &Server::sessionStarted, &s,
                     [&] { signalThread = QThread::currentThread(); });
    const QString name = uniqueName(QStringLiteral("where"));
    ASSERT_TRUE(s.listenLocal(name));

    LocalClient c(name);
    c.initialize();
    EXPECT_EQ(c.callToolText(QStringLiteral("where")), QStringLiteral("here"));
    const QJsonObject r =
            c.request(QStringLiteral("resources/read"), { { QStringLiteral("uri"), res.uri } });
    EXPECT_TRUE(QJsonDocument(r).toJson().contains("read"))
            << QJsonDocument(r).toJson().toStdString();
    EXPECT_TRUE(waitUntil([&] { return signalThread != nullptr; }));
    EXPECT_EQ(toolThread, mainThread);
    EXPECT_EQ(readerThread, mainThread);
    EXPECT_EQ(signalThread, mainThread);
    EXPECT_TRUE(waitUntil([&] { return s.sessionCount() == 1; }));
}

TEST(Threading, ACallMadeDuringABlockRunsOnceTheMainThreadIsBack)
{
    Server s(ServerThreading::WorkerThread);
    installStateTools(s); // app_status
    ToolDefinition def;
    def.name = QStringLiteral("echo");
    s.addTool(def, [](const QJsonObject &) {
        return ToolResult::text(QStringLiteral("late but fine"));
    });
    const QString name = uniqueName(QStringLiteral("late"));
    ASSERT_TRUE(s.listenLocal(name));

    bool waited = false;
    QJsonObject result;
    whileBlocked(name, [&](ThreadClient &c, std::atomic<bool> &unblock) {
        // Sent while the main thread is blocked: the call waits for it...
        c.request(2, QStringLiteral("tools/call"),
                  { { QStringLiteral("name"), QStringLiteral("echo") } }, 0);
        int id = 3;
        waited = aCallIsWaiting(statusUntil(c, id, aCallIsWaiting));
        unblock = true;
        result = c.wait(2, 5000); // ...and runs once the event loop is back
    });
    EXPECT_TRUE(waited);
    const QString text = resultText(result.value(QStringLiteral("result")).toObject());
    EXPECT_EQ(text, QStringLiteral("late but fine"));
}

TEST(Threading, DestroyingTheServerRunsTheCancelCallbacksOfCallsInFlight)
{
    std::atomic<int> cancelled = 0;
    QThread *cancelThread = nullptr;
    ToolCall held; // outlives the server: dropping the last handle would answer the call instead
    {
        Server s(ServerThreading::WorkerThread);
        ToolDefinition def;
        def.name = QStringLiteral("hold");
        s.addAsyncTool(def, [&](const ToolCall &call) {
            held = call;
            call.onCancelled([&] {
                ++cancelled;
                cancelThread = QThread::currentThread();
            });
        });
        const QString name = uniqueName(QStringLiteral("gone"));
        ASSERT_TRUE(s.listenLocal(name));
        LocalClient c(name);
        c.initialize();
        c.sendRequest(QStringLiteral("tools/call"),
                      { { QStringLiteral("name"), QStringLiteral("hold") } });
        ASSERT_TRUE(waitUntil([&] { return held.isValid(); }));
    } // ~Server ends the session on the worker, then runs the callback here
    EXPECT_EQ(cancelled, 1);
    EXPECT_EQ(cancelThread, QThread::currentThread());
}

// --- phase 4: the start timeout and app_status -------------------------------

namespace {

/// @brief A WorkerThread server with a short start timeout and a few tools.
struct TimeoutServer
{
    /// @brief Sets it up and listens on a unique name.
    explicit TimeoutServer(int timeoutMs = 300)
    {
        ServerLimits l;
        l.guiResponseTimeout = std::chrono::milliseconds(timeoutMs);
        s.setLimits(l);
        installStateTools(s); // app_status
        ToolDefinition def;
        def.name = QStringLiteral("echo");
        s.addTool(def, [this](const QJsonObject &) {
            ++ran;
            return ToolResult::text(QStringLiteral("ran"));
        });
        ToolDefinition slow;
        slow.name = QStringLiteral("slow");
        s.addAsyncTool(slow, [](const ToolCall &call) {
            // Started at once, but takes longer than the timeout to finish.
            QTimer::singleShot(600, call.context(), [call] {
                call.finish(ToolResult::text(QStringLiteral("slow but fine")));
            });
        });
        ResourceDefinition res;
        res.uri = QStringLiteral("test://r");
        res.name = QStringLiteral("r");
        s.addResource(res, [this](const QString &) {
            ++read;
            return ResourceContents::fromText(QStringLiteral("contents"));
        });
        name = uniqueName(QStringLiteral("timeout"));
        // Listen only after the tools above exist, so not in an initializer.
        // NOLINTNEXTLINE(cppcoreguidelines-prefer-member-initializer)
        listening = s.listenLocal(name);
    }

    Server s{ ServerThreading::WorkerThread }; ///< The server.
    QString name; ///< Its socket name.
    bool listening = false; ///< Whether listenLocal() worked.
    std::atomic<int> ran = 0; ///< Runs of "echo".
    std::atomic<int> read = 0; ///< Reads of test://r.
};

} // namespace

TEST(Threading, ACallTheMainThreadCannotStartInTimeFailsClearly)
{
    const TimeoutServer t;
    ASSERT_TRUE(t.listening);
    QJsonObject result;
    qint64 answeredAfter = -1;
    const bool duringTheBlock = whileBlocked(t.name, [&](ThreadClient &c, std::atomic<bool> &) {
        QElapsedTimer e;
        e.start();
        result = c.request(2, QStringLiteral("tools/call"),
                           { { QStringLiteral("name"), QStringLiteral("echo") } }, 3000);
        answeredAfter = e.elapsed();
    });
    const QJsonObject r = result.value(QStringLiteral("result")).toObject();
    EXPECT_TRUE(r.value(QStringLiteral("isError")).toBool())
            << QJsonDocument(result).toJson().toStdString();
    EXPECT_TRUE(resultText(r).contains(QStringLiteral("main thread has not responded")))
            << resultText(r).toStdString();
    EXPECT_TRUE(resultText(r).contains(QStringLiteral("`echo` could not run")));
    EXPECT_GE(answeredAfter, 250);
    EXPECT_TRUE(duringTheBlock); // answered during the block, not after it
    // And the handler didn't run late: a call queued behind it runs it only once.
    LocalClient after(t.name);
    after.initialize();
    EXPECT_EQ(after.callToolText(QStringLiteral("echo")), QStringLiteral("ran"));
    EXPECT_EQ(t.ran, 1);
}

TEST(Threading, AResourceReadTheMainThreadCannotStartInTimeFails)
{
    const TimeoutServer t;
    ASSERT_TRUE(t.listening);
    QJsonObject result;
    whileBlocked(t.name, [&](ThreadClient &c, std::atomic<bool> &) {
        result = c.request(2, QStringLiteral("resources/read"),
                           { { QStringLiteral("uri"), QStringLiteral("test://r") } }, 3000);
    });
    EXPECT_TRUE(result.value(QStringLiteral("error"))
                        .toObject()
                        .value(QStringLiteral("message"))
                        .toString()
                        .contains(QStringLiteral("reading test://r could not run")))
            << QJsonDocument(result).toJson().toStdString();
    // The reader didn't run late: a read queued behind it runs it only once.
    LocalClient after(t.name);
    after.initialize();
    after.request(QStringLiteral("resources/read"),
                  { { QStringLiteral("uri"), QStringLiteral("test://r") } });
    EXPECT_EQ(t.read, 1);
}

TEST(Threading, ACallThatStartedInTimeMayRunLonger)
{
    const TimeoutServer t;
    ASSERT_TRUE(t.listening);
    LocalClient c(t.name);
    c.initialize();
    EXPECT_EQ(c.callToolText(QStringLiteral("slow")), QStringLiteral("slow but fine"));
}

TEST(Threading, ATimeoutOfZeroWaits)
{
    const TimeoutServer t(0);
    ASSERT_TRUE(t.listening);
    QJsonObject result;
    bool waited = false;
    whileBlocked(t.name, [&](ThreadClient &c, std::atomic<bool> &unblock) {
        c.request(2, QStringLiteral("tools/call"),
                  { { QStringLiteral("name"), QStringLiteral("echo") } }, 0);
        // Still waiting well past the 300 ms the other tests time out at.
        int id = 3;
        waited = statusUntil(c, id,
                             [](const QJsonObject &f) {
                                 return aCallIsWaiting(f)
                                         && f.value(QStringLiteral("oldestWaitingMs")).toInt()
                                         >= 700;
                             })
                         .value(QStringLiteral("oldestWaitingMs"))
                         .toInt()
                >= 700;
        unblock = true;
        result = c.wait(2, 5000);
    });
    EXPECT_TRUE(waited);
    EXPECT_EQ(resultText(result.value(QStringLiteral("result")).toObject()), QStringLiteral("ran"));
}

TEST(Threading, AppStatusReportsABlockWhileItLasts)
{
    const TimeoutServer t(0); // the waiting call waits for as long as the block lasts
    ASSERT_TRUE(t.listening);
    QJsonObject status;
    whileBlocked(t.name, [&](ThreadClient &c, std::atomic<bool> &) {
        // A call that waits for the main thread, then the status while it waits.
        c.request(2, QStringLiteral("tools/call"),
                  { { QStringLiteral("name"), QStringLiteral("echo") } }, 0);
        int id = 3;
        status = statusUntil(c, id, [](const QJsonObject &f) {
            return f.value(QStringLiteral("mainThreadUnresponsiveMs")).toInt() >= 300;
        });
    });
    EXPECT_EQ(status.value(QStringLiteral("threading")).toString(), QStringLiteral("WorkerThread"));
    EXPECT_FALSE(status.value(QStringLiteral("mainThreadResponding")).toBool())
            << QJsonDocument(status).toJson().toStdString();
    EXPECT_GE(status.value(QStringLiteral("mainThreadUnresponsiveMs")).toInt(), 300);
    EXPECT_EQ(status.value(QStringLiteral("callsWaitingToStart")).toInt(), 1);

    // Afterwards it is responding again.
    LocalClient c(t.name);
    c.initialize();
    const QJsonObject after = c.callTool(QStringLiteral("app_status"));
    EXPECT_TRUE(after.value(QStringLiteral("structuredContent"))
                        .toObject()
                        .value(QStringLiteral("mainThreadResponding"))
                        .toBool());
}

TEST(Threading, AppStatusRightAfterALongCallSaysTheMainThreadResponds)
{
    // A call that keeps the main thread busy for longer than app_status's threshold, then
    // app_status as soon as it is answered. The main thread delivers only posted events, so
    // its heartbeat timer never fires: as on the macOS CI runner on 2026-12-09, where the main
    // thread went from tools/list to action_list and back without getting to it, and the
    // smoke test's app_status said "not responded for 0.3 s". Running calls is responding.
    Server s(ServerThreading::WorkerThread);
    installStateTools(s);
    ToolDefinition busy;
    busy.name = QStringLiteral("busy");
    s.addTool(busy, [](const QJsonObject &) {
        QThread::msleep(400);
        return ToolResult::text(QStringLiteral("done"));
    });
    const QString name = uniqueName(QStringLiteral("busy"));
    ASSERT_TRUE(s.listenLocal(name));

    std::atomic<bool> done = false;
    QJsonObject status;
    std::thread client([&] {
        ThreadClient c(name);
        c.request(1, QStringLiteral("initialize"), initializeParams());
        c.request(2, QStringLiteral("tools/call"),
                  { { QStringLiteral("name"), QStringLiteral("busy") } });
        status = c.request(3, QStringLiteral("tools/call"),
                           { { QStringLiteral("name"), QStringLiteral("app_status") } })
                         .value(QStringLiteral("result"))
                         .toObject()
                         .value(QStringLiteral("structuredContent"))
                         .toObject();
        done = true;
    });
    while (!done) {
        QCoreApplication::sendPostedEvents(); // the calls, but no timers
        QThread::msleep(5);
    }
    client.join();
    EXPECT_TRUE(status.value(QStringLiteral("mainThreadResponding")).toBool())
            << QJsonDocument(status).toJson().toStdString();
}

TEST(Threading, AListenIsToldOnlyOfChangesAfterItBegan)
{
    // A tool added before listenLocal() schedules a tools/list_changed that the server's
    // thread sends on its next turn. A client that listens before that turn has the list
    // with the tool already, and isn't told of it: only of the change after it began. (The
    // threaded smoke test on macOS CI, 2026-12-09: the bridge's listen, re-sent at once
    // after a restart, was told of the application's own start-up.)
    Server s(ServerThreading::WorkerThread);
    ToolDefinition early;
    early.name = QStringLiteral("early");
    s.addTool(early, [](const QJsonObject &) { return ToolResult::text(QStringLiteral("e")); });
    const QString name = uniqueName(QStringLiteral("listen"));
    ASSERT_TRUE(s.listenLocal(name));

    const QJsonObject meta{
        { QStringLiteral("io.modelcontextprotocol/protocolVersion"), QStringLiteral("2026-07-28") },
        { QStringLiteral("io.modelcontextprotocol/clientCapabilities"), QJsonObject() },
        { QStringLiteral("io.modelcontextprotocol/clientInfo"),
          QJsonObject{ { QStringLiteral("name"), QStringLiteral("t") },
                       { QStringLiteral("version"), QStringLiteral("1") } } }
    };
    std::atomic<bool> listening = false;
    std::atomic<bool> added = false;
    std::atomic<bool> done = false;
    QList<QJsonObject> seen;
    std::thread client([&] {
        ThreadClient c(name);
        c.send(1, QStringLiteral("subscriptions/listen"),
               { { QStringLiteral("notifications"),
                   QJsonObject{ { QStringLiteral("toolsListChanged"), true } } },
                 { QStringLiteral("_meta"), meta } });
        const auto acknowledged = [&c] {
            return std::any_of(c.others().cbegin(), c.others().cend(), [](const QJsonObject &m) {
                return m.value(QStringLiteral("method")).toString()
                        == QLatin1StringView("notifications/subscriptions/acknowledged");
            });
        };
        QElapsedTimer t;
        t.start();
        while (!acknowledged() && t.elapsed() < 5000)
            c.wait(-1, 20); // reads what arrives; no response has id -1
        listening = true;
        while (!added)
            QThread::msleep(5);
        // Answered after anything the server's thread sent before.
        c.request(2, QStringLiteral("tools/list"), { { QStringLiteral("_meta"), meta } });
        seen = c.others();
        done = true;
    });
    while (!listening)
        QThread::msleep(5); // the server's thread hasn't had its turn yet
    spin(100); // now it has: the early change goes out, to sessions from before it only
    ToolDefinition later;
    later.name = QStringLiteral("later");
    s.addTool(later, [](const QJsonObject &) { return ToolResult::text(QStringLiteral("l")); });
    spin(100);
    added = true;
    while (!done)
        spin(20);
    client.join();
    qsizetype changed = 0;
    for (const QJsonObject &m : std::as_const(seen)) {
        if (m.value(QStringLiteral("method")).toString()
            == QLatin1StringView("notifications/tools/list_changed"))
            ++changed;
    }
    EXPECT_EQ(changed, 1);
}

TEST(Threading, AppStatusInServerThreadModeSaysSo)
{
    Server s(ServerThreading::ServerThread);
    installStateTools(s);
    const QString name = uniqueName(QStringLiteral("guistatus"));
    ASSERT_TRUE(s.listenLocal(name));
    LocalClient c(name);
    c.initialize();
    const QJsonObject r = c.callTool(QStringLiteral("app_status"));
    const QJsonObject status = r.value(QStringLiteral("structuredContent")).toObject();
    EXPECT_EQ(status.value(QStringLiteral("threading")).toString(), QStringLiteral("ServerThread"));
    EXPECT_TRUE(status.value(QStringLiteral("mainThreadResponding")).toBool());
    EXPECT_TRUE(resultText(r).contains(QStringLiteral("SONDE_THREADED=1")))
            << resultText(r).toStdString();
}

TEST(Threading, AppStatusSaysWhenTheGlobalThreadPoolIsBusy)
{
    Server s(ServerThreading::WorkerThread); // read from the worker thread
    installStateTools(s);
    const QString name = uniqueName(QStringLiteral("poolstatus"));
    ASSERT_TRUE(s.listenLocal(name));
    LocalClient c(name);
    c.initialize();
    const auto pool = [&c] {
        return c.callTool(QStringLiteral("app_status"))
                .value(QStringLiteral("structuredContent"))
                .toObject()
                .value(QStringLiteral("threadPool"))
                .toObject();
    };
    const QJsonObject idle = pool();
    EXPECT_EQ(idle.value(QStringLiteral("max")).toInt(),
              QThreadPool::globalInstance()->maxThreadCount());

    QSemaphore started;
    QSemaphore release;
    QThreadPool::globalInstance()->start([&] {
        started.release();
        release.acquire();
    });
    started.acquire(); // running, so counted as active
    const QJsonObject r = c.callTool(QStringLiteral("app_status"));
    const QJsonObject busy = r.value(QStringLiteral("structuredContent"))
                                     .toObject()
                                     .value(QStringLiteral("threadPool"))
                                     .toObject();
    EXPECT_GE(busy.value(QStringLiteral("active")).toInt(), 1);
    EXPECT_TRUE(resultText(r).contains(QStringLiteral("Background work: ")))
            << resultText(r).toStdString();
    release.release();
    QThreadPool::globalInstance()->waitForDone();
}

// --- Phase 5: the event buffer on the worker -----------------------------------

namespace {

/// @brief A WorkerThread server with an event source "net", the log and the stalls.
struct EventServer
{
    /// @brief Sets it up and listens on a unique name.
    EventServer()
    {
        installStateTools(s); // app_status
        s.addEventSource(net);
        s.addEventSource(log);
        s.addEventSource(new StallEventSource(std::chrono::milliseconds(150)));
        name = uniqueName(QStringLiteral("events"));
        // Listen only after the sources above exist, so not in an initializer.
        // NOLINTNEXTLINE(cppcoreguidelines-prefer-member-initializer)
        listening = s.listenLocal(name);
    }

    Server s{ ServerThreading::WorkerThread }; ///< The server.
    EventSource *net = new EventSource(QStringLiteral("net")); ///< Emitted from other threads.
    LogEventSource *log = new LogEventSource; ///< The Qt log.
    QString name; ///< Its socket name.
    bool listening = false; ///< Whether listenLocal() worked.
};

/// @brief The text of a tools/call response.
QString responseText(const QJsonObject &response)
{
    return resultText(response.value(QStringLiteral("result")).toObject());
}

/// @brief A tools/call request's params.
QJsonObject callParams(const QString &tool, const QJsonObject &arguments = { })
{
    return { { QStringLiteral("name"), tool }, { QStringLiteral("arguments"), arguments } };
}

} // namespace

TEST(Threading, EventsFromOtherThreadsCanBeReadWhileTheMainThreadIsBlocked)
{
    const EventServer t;
    ASSERT_TRUE(t.listening);
    QJsonObject read;
    const bool duringTheBlock = whileBlocked(t.name, [&](ThreadClient &c, std::atomic<bool> &) {
        t.net->emitEvent(LogLevel::Warning, QStringLiteral("reply 42 arrived late"));
        qWarning("network thread: socket error 7");
        read = c.request(2, QStringLiteral("tools/call"), callParams(QStringLiteral("event_read")));
    });
    const QString text = responseText(read);
    EXPECT_TRUE(text.contains(QStringLiteral("reply 42 arrived late"))) << text.toStdString();
    EXPECT_TRUE(text.contains(QStringLiteral("socket error 7"))) << text.toStdString();
    EXPECT_TRUE(duringTheBlock);
}

TEST(Threading, EventsWaitIsAnsweredWhileTheMainThreadIsBlocked)
{
    const EventServer t;
    ASSERT_TRUE(t.listening);
    QJsonObject waited;
    const bool duringTheBlock = whileBlocked(t.name, [&](ThreadClient &c, std::atomic<bool> &) {
        // Wait for events after the last one so far: the event below matches whether it is
        // emitted before or after the wait reaches the server.
        const int last =
                c.request(2, QStringLiteral("tools/call"), callParams(QStringLiteral("event_read")))
                        .value(QStringLiteral("result"))
                        .toObject()
                        .value(QStringLiteral("structuredContent"))
                        .toObject()
                        .value(QStringLiteral("lastSequence"))
                        .toInt();
        c.request(3, QStringLiteral("tools/call"),
                  callParams(QStringLiteral("event_wait"),
                             { { QStringLiteral("sources"), QJsonArray{ QStringLiteral("net") } },
                               { QStringLiteral("sinceSequence"), last },
                               { QStringLiteral("timeoutMs"), 3000 } }),
                  0);
        std::thread emitter(
                [&] { t.net->emitEvent(LogLevel::Info, QStringLiteral("upload done")); });
        emitter.join();
        waited = c.wait(3, 4000);
    });
    const QJsonObject result = waited.value(QStringLiteral("result")).toObject();
    EXPECT_TRUE(result.value(QStringLiteral("structuredContent"))
                        .toObject()
                        .value(QStringLiteral("matched"))
                        .toBool())
            << QJsonDocument(waited).toJson().toStdString();
    EXPECT_TRUE(resultText(result).contains(QStringLiteral("upload done")));
    EXPECT_TRUE(duringTheBlock);
}

TEST(Threading, EventResourcesCanBeReadWhileTheMainThreadIsBlocked)
{
    const EventServer t;
    ASSERT_TRUE(t.listening);
    QJsonObject read;
    const bool duringTheBlock = whileBlocked(t.name, [&](ThreadClient &c, std::atomic<bool> &) {
        t.net->emitEvent(LogLevel::Info, QStringLiteral("connected"));
        read = c.request(2, QStringLiteral("resources/read"),
                         { { QStringLiteral("uri"), QStringLiteral("events://net") } });
    });
    const QString text = read.value(QStringLiteral("result"))
                                 .toObject()
                                 .value(QStringLiteral("contents"))
                                 .toArray()
                                 .at(0)
                                 .toObject()
                                 .value(QStringLiteral("text"))
                                 .toString();
    EXPECT_TRUE(text.contains(QStringLiteral("connected")))
            << QJsonDocument(read).toJson().toStdString();
    EXPECT_TRUE(duringTheBlock);
}

TEST(Threading, AppStatusListsTheLastStalls)
{
    Server s; // either mode
    installStateTools(s);
    s.addEventSource(new StallEventSource(std::chrono::milliseconds(150)));
    const QString name = uniqueName(QStringLiteral("stallstatus"));
    ASSERT_TRUE(s.listenLocal(name));
    spin(150);
    QThread::msleep(400); // a stall, reported once the event loop runs again
    LocalClient c(name);
    c.initialize();
    ASSERT_TRUE(waitUntil([&] {
        return !c.callTool(QStringLiteral("app_status"))
                        .value(QStringLiteral("structuredContent"))
                        .toObject()
                        .value(QStringLiteral("recentStalls"))
                        .toArray()
                        .isEmpty();
    }));
    const QJsonObject r = c.callTool(QStringLiteral("app_status"));
    EXPECT_TRUE(resultText(r).contains(QStringLiteral("\"recentStalls\"")))
            << resultText(r).toStdString();
    EXPECT_TRUE(resultText(r).contains(QStringLiteral("The main thread was blocked")));
}

TEST(Threading, ManyThreadsRecordingWhileClientsReadKeepsEveryEvent)
{
    Server s; // either mode; for ThreadSanitizer above all
    auto *net = new EventSource(QStringLiteral("net"));
    s.addEventSource(net);
    const QString name = uniqueName(QStringLiteral("stress"));
    ASSERT_TRUE(s.listenLocal(name));
    LocalClient c(name);
    c.initialize();

    constexpr int kThreads = 4;
    constexpr int kEach = 300;
    constexpr qsizetype kTotal = static_cast<qsizetype>(kThreads) * kEach;
    std::vector<std::thread> threads;
    threads.reserve(kThreads);
    for (int i = 0; i < kThreads; ++i) {
        threads.emplace_back([net, i] {
            for (int n = 0; n < kEach; ++n)
                net->emitEvent(LogLevel::Info, QStringLiteral("t%1 n%2").arg(i).arg(n));
        });
    }
    // Meanwhile: waits that some event answers, and reads.
    for (int round = 0; round < 5; ++round) {
        c.callTool(QStringLiteral("event_wait"), { { QStringLiteral("timeoutMs"), 200 } });
        c.callTool(QStringLiteral("event_read"), { { QStringLiteral("limit"), 50 } });
    }
    for (auto &th : threads)
        th.join();

    const QJsonObject r =
            c.callTool(QStringLiteral("event_read"), { { QStringLiteral("limit"), 2000 } });
    const QJsonObject sc = r.value(QStringLiteral("structuredContent")).toObject();
    EXPECT_EQ(sc.value(QStringLiteral("count")).toInt(), kTotal);
    EXPECT_EQ(sc.value(QStringLiteral("lastSequence")).toInt(), kTotal);
    // Every event also went out as a log notification, in sequence order.
    const auto sequences = [&] {
        QList<qint64> out;
        for (const QJsonObject &n : c.notifications()) {
            if (n.value(QStringLiteral("method")).toString() == u"notifications/message") {
                out << n.value(QStringLiteral("params"))
                                .toObject()
                                .value(QStringLiteral("data"))
                                .toObject()
                                .value(QStringLiteral("sequence"))
                                .toInteger();
            }
        }
        return out;
    };
    ASSERT_TRUE(waitUntil([&] { return sequences().size() >= kTotal; }));
    const QList<qint64> seen = sequences();
    EXPECT_EQ(seen.size(), kTotal);
    EXPECT_TRUE(std::is_sorted(seen.cbegin(), seen.cend()));
}

// --- design 0058: a call that blocks the main thread gets an answer ----------------------

namespace {

namespace {

/// @brief Queues 500 ms of other work on the main thread, then logs @p line there: the
///        line's queued delivery waits behind that work.
void logBehindOtherWork(const char *line)
{
    QMetaObject::invokeMethod(
            QCoreApplication::instance(), [] { QThread::msleep(500); }, Qt::QueuedConnection);
    qWarning("%s", line);
}

/// @brief Runs @p call (a tools/call or resources/read) with a client on another thread
///        while the main thread runs its loop, then an event_read for @p word at once.
/// @return The read's text.
QString readRightAfter(const QString &name, const QString &method, const QJsonObject &params,
                       const QString &word)
{
    std::atomic<bool> done = false;
    QString text;
    std::thread client([&] {
        ThreadClient c(name);
        c.request(1, QStringLiteral("initialize"), initializeParams());
        c.request(2, method, params);
        text = responseText(c.request(3, QStringLiteral("tools/call"),
                                      callParams(QStringLiteral("event_read"),
                                                 { { QStringLiteral("contains"), word } })));
        done = true;
    });
    while (!done)
        spin(20);
    client.join();
    return text;
}

} // namespace

TEST(Threading, ACallsLogIsInTheBufferByItsReply)
{
    // The threaded smoke test on Windows CI, 2026-12-14: object_set's qCDebug line wasn't
    // there for the event_read right after it (design 0110).
    EventServer t;
    ASSERT_TRUE(t.listening);
    ToolDefinition def;
    def.name = QStringLiteral("logs");
    t.s.addTool(def, [](const QJsonObject &) {
        logBehindOtherWork("logged by the call 4711");
        return ToolResult::text(QStringLiteral("done"));
    });
    const QString text = readRightAfter(t.name, QStringLiteral("tools/call"),
                                        callParams(QStringLiteral("logs")), QStringLiteral("4711"));
    EXPECT_TRUE(text.contains(QStringLiteral("logged by the call 4711"))) << text.toStdString();
}

TEST(Threading, AResourceReadsLogIsInTheBufferByItsReply)
{
    EventServer t;
    ASSERT_TRUE(t.listening);
    ResourceDefinition res;
    res.uri = QStringLiteral("test://logs");
    res.name = QStringLiteral("logs");
    t.s.addResource(res, [](const QString &) {
        logBehindOtherWork("logged by the read 4712");
        return ResourceContents::fromText(QStringLiteral("read"));
    });
    const QString text =
            readRightAfter(t.name, QStringLiteral("resources/read"),
                           { { QStringLiteral("uri"), res.uri } }, QStringLiteral("4712"));
    EXPECT_TRUE(text.contains(QStringLiteral("logged by the read 4712"))) << text.toStdString();
}

/// @brief A WorkerThread server with short limits, a stalls source whose events are kept,
///        and a tool and a resource that block the main thread until released.
struct BlockingServer
{
    /// @brief Sets it up, with @p blockedMs as limits.blockedCallTimeout, and listens.
    explicit BlockingServer(int blockedMs = 300)
    {
        ServerLimits l;
        l.guiResponseTimeout = std::chrono::milliseconds(300);
        l.blockedCallTimeout = std::chrono::milliseconds(blockedMs);
        s.setLimits(l);
        auto *stalls = new StallEventSource(std::chrono::milliseconds(100));
        s.addEventSource(stalls);
        QObject::connect(stalls, &EventSource::eventOccurred, &s,
                         [this](const Event &e) { events.append(e); });
        ToolDefinition stuck;
        stuck.name = QStringLiteral("stuck");
        s.addTool(stuck, [this](const QJsonObject &) {
            release.acquire(); // blocks the main thread until the test releases it
            return ToolResult::text(QStringLiteral("finished late"));
        });
        ToolDefinition echo;
        echo.name = QStringLiteral("echo");
        s.addTool(echo,
                  [](const QJsonObject &) { return ToolResult::text(QStringLiteral("ran")); });
        ToolDefinition slow;
        slow.name = QStringLiteral("slow");
        s.addAsyncTool(slow, [](const ToolCall &call) {
            // Returns at once and finishes later, while the main thread keeps responding.
            QTimer::singleShot(600, call.context(), [call] {
                call.finish(ToolResult::text(QStringLiteral("slow but fine")));
            });
        });
        ResourceDefinition res;
        res.uri = QStringLiteral("test://stuck");
        res.name = QStringLiteral("stuck");
        s.addResource(res, [this](const QString &) {
            release.acquire();
            return ResourceContents::fromText(QStringLiteral("read late"));
        });
        name = uniqueName(QStringLiteral("blockedcall"));
        // NOLINTNEXTLINE(cppcoreguidelines-prefer-member-initializer)
        listening = s.listenLocal(name);
    }

    /// @brief The stalls events that report calls answered early, so far.
    QList<Event> lateCallEvents() const
    {
        QList<Event> found;
        for (const Event &e : events) {
            if (e.data.contains(QStringLiteral("calls")))
                found << e;
        }
        return found;
    }

    Server s{ ServerThreading::WorkerThread }; ///< The server.
    QSemaphore release; ///< Released by the test to let the blocking handlers return.
    QList<Event> events; ///< The stalls events (main thread).
    QString name; ///< Its socket name.
    bool listening = false; ///< Whether listenLocal() worked.
};

/// @brief Runs @p body on a thread with an initialized ThreadClient while the main thread
///        runs its event loop, until the body is done.
void withClient(const QString &name, const std::function<void(ThreadClient &)> &body)
{
    std::atomic<bool> done = false;
    std::thread client([&] {
        ThreadClient c(name);
        c.request(1, QStringLiteral("initialize"), initializeParams());
        body(c);
        done = true;
    });
    while (!done)
        spin(20);
    client.join();
}

} // namespace

TEST(Threading, ACallThatBlocksTheMainThreadIsAnsweredWhileItBlocks)
{
    BlockingServer b;
    ASSERT_TRUE(b.listening);
    QJsonObject answer;
    QJsonObject during;
    withClient(b.name, [&](ThreadClient &c) {
        answer = c.request(2, QStringLiteral("tools/call"),
                           { { QStringLiteral("name"), QStringLiteral("stuck") } }, 10000);
        // Still blocked: a call that needs the main thread fails at the start limit.
        during = c.request(3, QStringLiteral("tools/call"),
                           { { QStringLiteral("name"), QStringLiteral("echo") } }, 10000);
        b.release.release(); // only now can the handler return
    });
    const QJsonObject r = answer.value(QStringLiteral("result")).toObject();
    EXPECT_TRUE(r.value(QStringLiteral("isError")).toBool())
            << QJsonDocument(answer).toJson().toStdString();
    const QString text = resultText(r);
    EXPECT_TRUE(text.contains(QStringLiteral("`stuck` started"))
                && text.contains(QStringLiteral("the main thread has been blocked inside it")))
            << text.toStdString();
    const QJsonObject fields = r.value(QStringLiteral("structuredContent")).toObject();
    EXPECT_TRUE(fields.value(QStringLiteral("blockedInside")).toBool());
    EXPECT_GE(fields.value(QStringLiteral("blockedMs")).toInteger(), 300);
    EXPECT_TRUE(resultText(during.value(QStringLiteral("result")).toObject())
                        .contains(QStringLiteral("`echo` could not run")))
            << QJsonDocument(during).toJson().toStdString();
}

TEST(Threading, ACallAnsweredEarlyThatFinishesIsReportedInTheStallsEvent)
{
    BlockingServer b;
    ASSERT_TRUE(b.listening);
    withClient(b.name, [&](ThreadClient &c) {
        c.request(2, QStringLiteral("tools/call"),
                  { { QStringLiteral("name"), QStringLiteral("stuck") } }, 10000);
        b.release.release();
    });
    ASSERT_TRUE(waitUntil([&] { return !b.lateCallEvents().isEmpty(); }));
    const Event e = b.lateCallEvents().constFirst();
    const QJsonArray calls = e.data.value(QStringLiteral("calls")).toArray();
    ASSERT_EQ(calls.size(), 1);
    const QJsonObject call = calls.at(0).toObject();
    EXPECT_EQ(call.value(QStringLiteral("call")).toString(), QStringLiteral("stuck"));
    EXPECT_EQ(call.value(QStringLiteral("outcome")).toString(), QStringLiteral("finished late"));
    EXPECT_GE(call.value(QStringLiteral("tookMs")).toInteger(),
              call.value(QStringLiteral("answeredAfterMs")).toInteger());
    EXPECT_TRUE(e.message.contains(QStringLiteral("stuck, answered after")))
            << e.message.toStdString();
}

TEST(Threading, AResourceReadThatBlocksTheMainThreadIsAnsweredWhileItBlocks)
{
    BlockingServer b;
    ASSERT_TRUE(b.listening);
    QJsonObject answer;
    withClient(b.name, [&](ThreadClient &c) {
        answer = c.request(2, QStringLiteral("resources/read"),
                           { { QStringLiteral("uri"), QStringLiteral("test://stuck") } }, 10000);
        b.release.release();
    });
    EXPECT_TRUE(answer.value(QStringLiteral("error"))
                        .toObject()
                        .value(QStringLiteral("message"))
                        .toString()
                        .contains(QStringLiteral("reading test://stuck started")))
            << QJsonDocument(answer).toJson().toStdString();
    ASSERT_TRUE(waitUntil([&] { return !b.lateCallEvents().isEmpty(); }));
    const QJsonObject call = b.lateCallEvents()
                                     .constFirst()
                                     .data.value(QStringLiteral("calls"))
                                     .toArray()
                                     .at(0)
                                     .toObject();
    EXPECT_EQ(call.value(QStringLiteral("call")).toString(),
              QStringLiteral("reading test://stuck"));
    EXPECT_EQ(call.value(QStringLiteral("outcome")).toString(), QStringLiteral("read"));
}

/// @brief The stalls events that name the calls the main thread was in (design 0116).
QList<Event> insideCallEvents(const QList<Event> &events, bool ongoing)
{
    QList<Event> found;
    for (const Event &e : events) {
        if (e.data.contains(QStringLiteral("insideCalls"))
            && e.data.value(QStringLiteral("ongoing")).toBool() == ongoing)
            found << e;
    }
    return found;
}

/// @brief Blocks @p b's main thread inside @p request (a call to "stuck" or a read of
///        "test://stuck") for @p blockMs, then lets it return.
void blockInside(BlockingServer &b, const QString &method, const QJsonObject &params, int blockMs)
{
    withClient(b.name, [&](ThreadClient &c) {
        // The stall's length, not a wait for something: the handler blocks until then.
        std::thread releaser([&] {
            std::this_thread::sleep_for(std::chrono::milliseconds(blockMs));
            b.release.release();
        });
        c.request(2, method, params, 10000);
        releaser.join();
    });
}

TEST(Threading, AStallInsideACallNamesTheCall)
{
    BlockingServer b(60000); // never answered early: the call returns by itself
    ASSERT_TRUE(b.listening);
    blockInside(b, QStringLiteral("tools/call"),
                { { QStringLiteral("name"), QStringLiteral("stuck") } }, 600);
    ASSERT_TRUE(waitUntil([&] { return !insideCallEvents(b.events, false).isEmpty(); }));
    const Event e = insideCallEvents(b.events, false).constFirst();
    const QJsonArray inside = e.data.value(QStringLiteral("insideCalls")).toArray();
    ASSERT_EQ(inside.size(), 1) << QJsonDocument(inside).toJson().toStdString();
    const QJsonObject call = inside.at(0).toObject();
    EXPECT_EQ(call.value(QStringLiteral("call")).toString(), QStringLiteral("stuck"));
    // It started within the stall's first tick, and ran about as long as the stall.
    EXPECT_GE(call.value(QStringLiteral("startedMs")).toInteger(), -100);
    EXPECT_LE(call.value(QStringLiteral("startedMs")).toInteger(), 200);
    EXPECT_GE(call.value(QStringLiteral("ranMs")).toInteger(), 500);
    EXPECT_TRUE(e.message.contains(QStringLiteral("Inside Sonde's `stuck` call")))
            << e.message.toStdString();
    EXPECT_FALSE(e.data.contains(QStringLiteral("calls"))); // none was answered early
}

TEST(Threading, AStallInsideAResourceReadNamesTheRead)
{
    BlockingServer b(60000);
    ASSERT_TRUE(b.listening);
    blockInside(b, QStringLiteral("resources/read"),
                { { QStringLiteral("uri"), QStringLiteral("test://stuck") } }, 600);
    ASSERT_TRUE(waitUntil([&] { return !insideCallEvents(b.events, false).isEmpty(); }));
    const QJsonObject call = insideCallEvents(b.events, false)
                                     .constFirst()
                                     .data.value(QStringLiteral("insideCalls"))
                                     .toArray()
                                     .at(0)
                                     .toObject();
    EXPECT_EQ(call.value(QStringLiteral("call")).toString(),
              QStringLiteral("reading test://stuck"));
}

TEST(Threading, AnOngoingStallNamesTheCallStillRunning)
{
    BlockingServer b(60000);
    ASSERT_TRUE(b.listening);
    auto *stalls = b.s.findChild<StallEventSource *>();
    ASSERT_NE(stalls, nullptr);
    stalls->setOngoingAfter(std::chrono::milliseconds(300));
    blockInside(b, QStringLiteral("tools/call"),
                { { QStringLiteral("name"), QStringLiteral("stuck") } }, 1500);
    ASSERT_TRUE(waitUntil([&] { return !insideCallEvents(b.events, true).isEmpty(); }));
    const QList<Event> ongoing = insideCallEvents(b.events, true);
    ASSERT_FALSE(ongoing.isEmpty());
    const QJsonObject call = ongoing.constFirst()
                                     .data.value(QStringLiteral("insideCalls"))
                                     .toArray()
                                     .at(0)
                                     .toObject();
    EXPECT_EQ(call.value(QStringLiteral("call")).toString(), QStringLiteral("stuck"));
    EXPECT_FALSE(call.contains(QStringLiteral("ranMs"))); // still running then
    EXPECT_TRUE(ongoing.constFirst().message.contains(QStringLiteral("still running")))
            << ongoing.constFirst().message.toStdString();
}

TEST(Threading, ACallThatFinishesLaterWhileTheMainThreadRespondsIsNotAnsweredEarly)
{
    const BlockingServer b(100); // the limit is far shorter than the call
    ASSERT_TRUE(b.listening);
    LocalClient c(b.name);
    c.initialize();
    EXPECT_EQ(c.callToolText(QStringLiteral("slow")), QStringLiteral("slow but fine"));
}

TEST(Threading, ABlockedCallTimeoutOfZeroWaitsForTheCall)
{
    BlockingServer b(0);
    ASSERT_TRUE(b.listening);
    QJsonObject first;
    QJsonObject answer;
    withClient(b.name, [&](ThreadClient &c) {
        // Not answered while the handler blocks: well past where a limit would answer.
        first = c.request(2, QStringLiteral("tools/call"),
                          { { QStringLiteral("name"), QStringLiteral("stuck") } }, 1000);
        b.release.release();
        // Its own answer arrives once the handler returns.
        answer = c.wait(2, 5000);
    });
    EXPECT_TRUE(first.isEmpty()) << QJsonDocument(first).toJson().toStdString();
    EXPECT_EQ(resultText(answer.value(QStringLiteral("result")).toObject()),
              QStringLiteral("finished late"))
            << QJsonDocument(answer).toJson().toStdString();
}
