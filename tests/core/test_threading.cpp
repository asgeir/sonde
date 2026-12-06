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
        const QJsonObject message{ { QStringLiteral("jsonrpc"), QStringLiteral("2.0") },
                                   { QStringLiteral("id"), id },
                                   { QStringLiteral("method"), method },
                                   { QStringLiteral("params"), params } };
        m_socket.write(QJsonDocument(message).toJson(QJsonDocument::Compact) + '\n');
        m_socket.waitForBytesWritten(1000);
        return wait(id, timeoutMs);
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
            }
            m_socket.waitForReadyRead(50);
        }
        return { };
    }

private:
    QLocalSocket m_socket; ///< Connection to the server.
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

    std::atomic<bool> answered = false;
    std::atomic<qint64> pingMs = -1;
    std::thread client([&] {
        ThreadClient c(name);
        if (c.request(1, QStringLiteral("initialize"), initializeParams())
                    .contains(QStringLiteral("result"))) {
            QElapsedTimer t;
            t.start();
            const bool ping =
                    c.request(2, QStringLiteral("ping")).contains(QStringLiteral("result"));
            pingMs = t.elapsed();
            const bool list =
                    c.request(3, QStringLiteral("tools/list")).contains(QStringLiteral("result"));
            answered = ping && list;
        }
    });
    QThread::msleep(1500); // the main thread is "frozen" while the client talks to the worker
    client.join();
    EXPECT_TRUE(answered);
    EXPECT_GE(pingMs, 0);
    EXPECT_LT(pingMs, 1000);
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
    ToolDefinition def;
    def.name = QStringLiteral("echo");
    s.addTool(def, [](const QJsonObject &) {
        return ToolResult::text(QStringLiteral("late but fine"));
    });
    const QString name = uniqueName(QStringLiteral("late"));
    ASSERT_TRUE(s.listenLocal(name));

    std::atomic<bool> sent = false;
    QJsonObject result;
    std::thread client([&] {
        ThreadClient c(name);
        c.request(1, QStringLiteral("initialize"), initializeParams());
        sent = true;
        result = c.request(2, QStringLiteral("tools/call"),
                           { { QStringLiteral("name"), QStringLiteral("echo") } }, 5000);
    });
    while (!sent)
        QThread::msleep(5);
    QThread::msleep(500); // blocked: the call waits for this thread...
    QElapsedTimer t;
    t.start();
    while (t.elapsed() < 2000)
        spin(20); // ...and runs once the event loop is back
    client.join(); // orders the client's writes before the reads below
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

/// @brief Runs @p body on a thread with a ThreadClient while the main thread sleeps @p blockMs,
///        then lets the main thread's event loop run for @p afterMs.
void whileBlocked(const QString &name, int blockMs, int afterMs,
                  const std::function<void(ThreadClient &)> &body)
{
    std::atomic<bool> ready = false;
    std::thread client([&] {
        ThreadClient c(name);
        c.request(1, QStringLiteral("initialize"), initializeParams());
        ready = true;
        body(c);
    });
    while (!ready)
        QThread::msleep(5);
    QThread::msleep(static_cast<unsigned long>(blockMs));
    QElapsedTimer t;
    t.start();
    while (t.elapsed() < afterMs)
        spin(20);
    client.join();
}

} // namespace

TEST(Threading, ACallTheMainThreadCannotStartInTimeFailsClearly)
{
    const TimeoutServer t;
    ASSERT_TRUE(t.listening);
    QJsonObject result;
    qint64 answeredAfter = -1;
    whileBlocked(t.name, 1200, 300, [&](ThreadClient &c) {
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
    EXPECT_LT(answeredAfter, 1000); // answered during the block, not after it
    EXPECT_EQ(t.ran, 0); // and the handler didn't run late
}

TEST(Threading, AResourceReadTheMainThreadCannotStartInTimeFails)
{
    const TimeoutServer t;
    ASSERT_TRUE(t.listening);
    QJsonObject result;
    whileBlocked(t.name, 1000, 300, [&](ThreadClient &c) {
        result = c.request(2, QStringLiteral("resources/read"),
                           { { QStringLiteral("uri"), QStringLiteral("test://r") } }, 3000);
    });
    EXPECT_TRUE(result.value(QStringLiteral("error"))
                        .toObject()
                        .value(QStringLiteral("message"))
                        .toString()
                        .contains(QStringLiteral("reading test://r could not run")))
            << QJsonDocument(result).toJson().toStdString();
    EXPECT_EQ(t.read, 0);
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
    whileBlocked(t.name, 700, 500, [&](ThreadClient &c) {
        result = c.request(2, QStringLiteral("tools/call"),
                           { { QStringLiteral("name"), QStringLiteral("echo") } }, 3000);
    });
    EXPECT_EQ(resultText(result.value(QStringLiteral("result")).toObject()), QStringLiteral("ran"));
}

TEST(Threading, AppStatusReportsABlockWhileItLasts)
{
    const TimeoutServer t(2000); // long enough that the waiting call is still waiting
    ASSERT_TRUE(t.listening);
    QJsonObject during;
    whileBlocked(t.name, 1200, 200, [&](ThreadClient &c) {
        // A call that waits for the main thread, then the status while it waits.
        c.request(2, QStringLiteral("tools/call"),
                  { { QStringLiteral("name"), QStringLiteral("echo") } }, 50);
        QThread::msleep(600);
        during = c.request(3, QStringLiteral("tools/call"),
                           { { QStringLiteral("name"), QStringLiteral("app_status") } }, 1000);
    });
    const QJsonObject status = during.value(QStringLiteral("result"))
                                       .toObject()
                                       .value(QStringLiteral("structuredContent"))
                                       .toObject();
    EXPECT_EQ(status.value(QStringLiteral("threading")).toString(), QStringLiteral("WorkerThread"));
    EXPECT_FALSE(status.value(QStringLiteral("mainThreadResponding")).toBool())
            << QJsonDocument(during).toJson().toStdString();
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
    qint64 answeredAfter = -1;
    whileBlocked(t.name, 1200, 200, [&](ThreadClient &c) {
        t.net->emitEvent(LogLevel::Warning, QStringLiteral("reply 42 arrived late"));
        qWarning("network thread: socket error 7");
        QElapsedTimer e;
        e.start();
        read = c.request(2, QStringLiteral("tools/call"), callParams(QStringLiteral("event_read")));
        answeredAfter = e.elapsed();
    });
    const QString text = responseText(read);
    EXPECT_TRUE(text.contains(QStringLiteral("reply 42 arrived late"))) << text.toStdString();
    EXPECT_TRUE(text.contains(QStringLiteral("socket error 7"))) << text.toStdString();
    EXPECT_LT(answeredAfter, 800); // during the block
}

TEST(Threading, EventsWaitIsAnsweredWhileTheMainThreadIsBlocked)
{
    const EventServer t;
    ASSERT_TRUE(t.listening);
    QJsonObject waited;
    qint64 answeredAfter = -1;
    whileBlocked(t.name, 1500, 200, [&](ThreadClient &c) {
        std::thread emitter([&] {
            QThread::msleep(200);
            t.net->emitEvent(LogLevel::Info, QStringLiteral("upload done"));
        });
        QElapsedTimer e;
        e.start();
        waited = c.request(
                2, QStringLiteral("tools/call"),
                callParams(QStringLiteral("event_wait"),
                           { { QStringLiteral("sources"), QJsonArray{ QStringLiteral("net") } },
                             { QStringLiteral("timeoutMs"), 3000 } }),
                4000);
        answeredAfter = e.elapsed();
        emitter.join();
    });
    const QJsonObject result = waited.value(QStringLiteral("result")).toObject();
    EXPECT_TRUE(result.value(QStringLiteral("structuredContent"))
                        .toObject()
                        .value(QStringLiteral("matched"))
                        .toBool())
            << QJsonDocument(waited).toJson().toStdString();
    EXPECT_TRUE(resultText(result).contains(QStringLiteral("upload done")));
    EXPECT_GE(answeredAfter, 150);
    EXPECT_LT(answeredAfter, 1000); // during the block
}

TEST(Threading, EventResourcesCanBeReadWhileTheMainThreadIsBlocked)
{
    const EventServer t;
    ASSERT_TRUE(t.listening);
    QJsonObject read;
    qint64 answeredAfter = -1;
    whileBlocked(t.name, 1200, 200, [&](ThreadClient &c) {
        t.net->emitEvent(LogLevel::Info, QStringLiteral("connected"));
        QElapsedTimer e;
        e.start();
        read = c.request(2, QStringLiteral("resources/read"),
                         { { QStringLiteral("uri"), QStringLiteral("events://net") } });
        answeredAfter = e.elapsed();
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
    EXPECT_LT(answeredAfter, 800);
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
