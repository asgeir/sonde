// Threads without an event loop (design 0062): a thread port that the thread pumps, woken
// while it waits, and failing clearly when it doesn't pump or ends; a QObject on a pumped
// QThread; and a snapshot that a thread publishes without ever waiting.

#include <sonde/introspectiontools.h>
#include <sonde/objecttree.h>
#include <sonde/server.h>
#include <sonde/threadport.h>

#include "testsupport.h"
#include "threadport_p.h"
#include "workerobject.h"

#include <QtCore/QElapsedTimer>
#include <QtCore/QJsonArray>
#include <QtCore/QPointer>
#include <QtCore/QThread>

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>

using namespace Sonde;
using namespace SondeTest;
using namespace std::chrono_literals;

namespace {

/// @brief A plain std::thread with a port and one object, "counter-loop": a count it reads
///        and writes on its own thread, noting which thread did. It waits for work on a
///        condition variable, woken by Sonde through the port, or pumps every few ms.
class PumpedThread
{
public:
    /// @brief Starts it; with @p wakeable, it waits until woken, else it polls.
    explicit PumpedThread(bool wakeable, bool pumps = true)
        : m_wakeable(wakeable), m_pumps(pumps), m_thread([this] { run(); })
    {
        // Until its port is up, so the tests find it.
        std::unique_lock lock(m_mutex);
        m_cv.wait(lock, [this] { return m_ready; });
    }
    /// @brief Ends the thread, and with it the port.
    ~PumpedThread() { stop(); }
    PumpedThread(const PumpedThread &) = delete;
    PumpedThread &operator=(const PumpedThread &) = delete;

    /// @brief Ends the thread now.
    void stop()
    {
        {
            const std::scoped_lock lock(m_mutex);
            m_stop = true;
        }
        m_cv.notify_all();
        if (m_thread.joinable())
            m_thread.join();
    }

    /// @brief Starts pumping, in a thread made not to.
    void startPumping() { m_pumps = true; }

    std::atomic<int> count{ 0 }; ///< The object's value.
    std::atomic<bool> touchedElsewhere{ false }; ///< Read or written off this thread.
    std::thread::id id; ///< The thread's id.

private:
    /// @brief The thread: a port, an object, and a loop that pumps.
    void run()
    {
        id = std::this_thread::get_id();
        ThreadPort port("pumper");
        if (m_wakeable) {
            port.setWake([this] {
                {
                    const std::scoped_lock lock(m_mutex);
                    m_woken = true;
                }
                m_cv.notify_all();
            });
        }
        port.addObject({ "Counter", "counter-loop",
                         [this] {
                             note();
                             return Values{ { "count", count.load() } };
                         },
                         [this](const std::string &name, const Value &v) {
                             note();
                             const auto *i = std::get_if<std::int64_t>(&v.variant());
                             if (name != "count" || !i)
                                 return false;
                             count = static_cast<int>(*i);
                             return true;
                         } });
        {
            const std::scoped_lock lock(m_mutex);
            m_ready = true;
        }
        m_cv.notify_all();
        std::unique_lock lock(m_mutex);
        while (!m_stop) {
            if (m_wakeable) {
                m_cv.wait(lock, [this] { return m_woken || m_stop; });
                m_woken = false;
            } else {
                m_cv.wait_for(lock, 5ms, [this] { return m_stop; });
            }
            lock.unlock();
            if (m_pumps)
                port.pump();
            lock.lock();
        }
    }

    /// @brief Notes the thread a read or write runs on.
    void note()
    {
        if (std::this_thread::get_id() != id)
            touchedElsewhere = true;
    }

    bool m_wakeable; ///< Waits until woken, rather than polling.
    std::atomic<bool> m_pumps; ///< Calls pump() at all.
    std::mutex m_mutex; ///< Guards what follows.
    std::condition_variable m_cv; ///< Ready, woken, or stop.
    bool m_ready = false; ///< The port is up.
    bool m_woken = false; ///< Sonde queued a request.
    bool m_stop = false; ///< stop() was called.
    std::thread m_thread; ///< The thread.
};

/// @brief A server with the introspection tools, limits of @p limitMs, and a client.
class ThreadPortTest : public ::testing::Test
{
protected:
    /// @brief Listens, with a 300 ms limit for a thread to take a request.
    void SetUp() override
    {
        ServerLimits limits;
        limits.guiResponseTimeout = 300ms;
        server.setLimits(limits);
        installIntrospectionTools(server);
        name = uniqueName(QStringLiteral("ports"));
        ASSERT_TRUE(server.listenLocal(name));
        client = std::make_unique<LocalClient>(name);
        client->initialize();
    }

    /// @brief Calls @p tool and returns its result.
    QJsonObject call(const QString &tool, const QJsonObject &args)
    {
        return client->callTool(tool, args);
    }

    Server server; ///< Under test.
    QString name; ///< Its socket's name.
    std::unique_ptr<LocalClient> client; ///< Connected and initialized.
};

} // namespace

TEST_F(ThreadPortTest, APumpedThreadsObjectIsReadAndWrittenOnItsThread)
{
    PumpedThread thread(false);
    const QString tree = resultText(call(QStringLiteral("object_tree"), { }));
    EXPECT_TRUE(tree.contains(QStringLiteral("Sonde::Thread#pumper"))) << tree.toStdString();
    EXPECT_TRUE(tree.contains(QStringLiteral("Counter#counter-loop"))) << tree.toStdString();

    thread.count = 7;
    const QString inspected =
            resultText(call(QStringLiteral("object_inspect"),
                            { { QStringLiteral("object"), QStringLiteral("counter-loop") } }));
    EXPECT_TRUE(inspected.contains(QStringLiteral("count (dynamic) = 7")))
            << inspected.toStdString();

    const QString set =
            resultText(call(QStringLiteral("object_set"),
                            { { QStringLiteral("object"), QStringLiteral("counter-loop") },
                              { QStringLiteral("property"), QStringLiteral("count") },
                              { QStringLiteral("value"), 5 } }));
    EXPECT_TRUE(set.endsWith(QStringLiteral("count = 5"))) << set.toStdString();
    EXPECT_EQ(thread.count.load(), 5);
    EXPECT_FALSE(thread.touchedElsewhere.load());
}

TEST_F(ThreadPortTest, AStructuredInspectReadsAPortObjectOnItsThread)
{
    PumpedThread thread(false);
    thread.count = 7;
    const QJsonObject r = client->callToolWithMeta(
            QStringLiteral("object_inspect"),
            { { QStringLiteral("object"), QStringLiteral("counter-loop") } },
            { { QStringLiteral("sonde/structured"), true } });
    const QJsonObject s = r.value(QStringLiteral("structuredContent")).toObject();
    EXPECT_EQ(s.value(QStringLiteral("class")), QStringLiteral("Counter"))
            << resultText(r).toStdString();
    EXPECT_EQ(s.value(QStringLiteral("name")), QStringLiteral("counter-loop"));
    bool found = false;
    for (const auto &p : s.value(QStringLiteral("properties")).toArray()) {
        if (p.toObject().value(QStringLiteral("name")) == QStringLiteral("count")) {
            found = true;
            EXPECT_EQ(p.toObject().value(QStringLiteral("value")), 7);
            EXPECT_TRUE(p.toObject().value(QStringLiteral("dynamic")).toBool());
        }
    }
    EXPECT_TRUE(found) << resultText(r).toStdString();
    EXPECT_FALSE(thread.touchedElsewhere.load());
}

TEST_F(ThreadPortTest, AThreadWaitingForWorkIsWokenToPump)
{
    PumpedThread thread(true);
    thread.count = 3;
    const QString inspected =
            resultText(call(QStringLiteral("object_inspect"),
                            { { QStringLiteral("object"), QStringLiteral("counter-loop") } }));
    EXPECT_TRUE(inspected.contains(QStringLiteral("count (dynamic) = 3")))
            << inspected.toStdString();
    EXPECT_FALSE(thread.touchedElsewhere.load());
}

TEST_F(ThreadPortTest, AThreadThatDoesntPumpFailsClearly)
{
    const PumpedThread thread(false, false);
    const QJsonObject r = call(QStringLiteral("object_inspect"),
                               { { QStringLiteral("object"), QStringLiteral("counter-loop") } });
    EXPECT_TRUE(r.value(QStringLiteral("isError")).toBool());
    EXPECT_TRUE(resultText(r).contains(QStringLiteral("didn't pump its port within 0.3 s")))
            << resultText(r).toStdString();
}

TEST_F(ThreadPortTest, AThreadThatPumpsAfterTheLimitDoesntAnswerAnEndedCall)
{
    PumpedThread thread(false, false);
    const QJsonObject r = call(QStringLiteral("object_set"),
                               { { QStringLiteral("object"), QStringLiteral("counter-loop") },
                                 { QStringLiteral("property"), QStringLiteral("count") },
                                 { QStringLiteral("value"), 5 } });
    ASSERT_TRUE(r.value(QStringLiteral("isError")).toBool()) << resultText(r).toStdString();
    // The ended call's context goes with the next turn of the loop.
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    // The request still runs when the thread pumps; its answer must find no call to finish.
    const auto port = Detail::portNamed("pumper");
    ASSERT_NE(port, nullptr);
    thread.startPumping();
    ASSERT_TRUE(waitUntil([&] { return port->pending.load() == 0 && thread.count.load() == 5; }));
    QCoreApplication::sendPostedEvents();
    QCoreApplication::processEvents();
    const QString inspected =
            resultText(call(QStringLiteral("object_inspect"),
                            { { QStringLiteral("object"), QStringLiteral("counter-loop") } }));
    EXPECT_TRUE(inspected.contains(QStringLiteral("count (dynamic) = 5")))
            << inspected.toStdString();
}

TEST_F(ThreadPortTest, ARequestWaitingWhenThePortEndsFails)
{
    // No limit: only the port's end answers.
    ServerLimits limits;
    limits.guiResponseTimeout = 0ms;
    server.setLimits(limits);
    auto thread = std::make_unique<PumpedThread>(false, false);
    const int id = client->sendRequest(
            QStringLiteral("tools/call"),
            { { QStringLiteral("name"), QStringLiteral("object_inspect") },
              { QStringLiteral("arguments"),
                QJsonObject{ { QStringLiteral("object"), QStringLiteral("counter-loop") } } } });
    // Once the request is queued at the port, end the thread.
    const auto port = Detail::portNamed("pumper");
    ASSERT_NE(port, nullptr);
    ASSERT_TRUE(waitUntil([&] { return port->pending.load() > 0; }));
    thread->stop();
    const QJsonObject response = client->waitForResponse(id);
    EXPECT_TRUE(resultText(response.value(QStringLiteral("result")).toObject())
                        .contains(QStringLiteral("The thread has ended")))
            << QJsonDocument(response).toJson().toStdString();
}

TEST(ThreadPorts, APortEndsOnlyOnceAWakeCallHasReturned)
{
    std::mutex mutex;
    std::condition_variable cv;
    bool ready = false; // the port exists, with its wake function
    bool woken = false; // the wake function is running
    bool release = false; // it may return
    std::atomic<bool> wakeReturned{ false };
    std::atomic<bool> ended{ false }; // ~ThreadPort returned
    bool returnedBeforeEnd = false;

    std::thread owner([&] {
        auto port = std::make_unique<ThreadPort>("ending");
        port->setWake([&] {
            std::unique_lock lock(mutex);
            woken = true;
            cv.notify_all();
            cv.wait(lock, [&] { return release; });
            wakeReturned = true;
        });
        {
            std::unique_lock lock(mutex);
            ready = true;
            cv.notify_all();
            cv.wait(lock, [&] { return woken; });
        }
        port.reset(); // while the wake still runs
        returnedBeforeEnd = wakeReturned.load();
        ended = true;
    });
    // Sonde's side: a request, whose wake blocks until released.
    std::thread poster([&] {
        {
            std::unique_lock lock(mutex);
            cv.wait(lock, [&] { return ready; });
        }
        const auto state = Detail::portNamed("ending");
        if (state)
            state->post({ [] { }, { } });
    });
    {
        std::unique_lock lock(mutex);
        cv.wait(lock, [&] { return woken; });
    }
    // The destructor must still be waiting: give it every chance to return wrongly.
    const auto deadline = std::chrono::steady_clock::now() + 200ms;
    while (!ended && std::chrono::steady_clock::now() < deadline)
        std::this_thread::yield();
    EXPECT_FALSE(ended.load()) << "the port ended while its wake function was running";
    {
        const std::scoped_lock lock(mutex);
        release = true;
    }
    cv.notify_all();
    poster.join();
    owner.join();
    EXPECT_TRUE(returnedBeforeEnd);
}

TEST(ThreadPorts, SetWakeWaitsOnlyForThePreviousWakeFunction)
{
    // The thread swaps its wake function while holding a lock the new one takes. A request
    // arriving meanwhile calls the new one, which waits for that lock: setWake() must not
    // wait for it in turn, only for the previous function's call.
    std::mutex mutex;
    std::condition_variable cv;
    bool firstRunning = false; // the previous function is running
    bool releaseFirst = false; // it may return
    bool secondRunning = false; // the new function is running
    std::timed_mutex threadLock; // what the new function needs, held around setWake()
    std::atomic<bool> secondGotTheLock{ false };
    const auto waitFor = [&](const bool &flag) {
        std::unique_lock lock(mutex);
        return cv.wait_for(lock, 5s, [&flag] { return flag; });
    };
    const auto set = [&](bool &flag) {
        {
            const std::scoped_lock lock(mutex);
            flag = true;
        }
        cv.notify_all();
    };

    ThreadPort port("swapping");
    port.setWake([&] {
        set(firstRunning);
        waitFor(releaseFirst);
    });
    const auto state = Detail::portNamed("swapping");
    ASSERT_NE(state, nullptr);
    std::thread first([&] { state->post({ [] { }, { } }); });
    ASSERT_TRUE(waitFor(firstRunning));
    const std::shared_ptr<Detail::PortState::Wake> previous = [&] {
        const std::scoped_lock lock(state->mutex);
        return state->wake;
    }();

    std::thread swapper([&] {
        const std::scoped_lock held(threadLock);
        port.setWake([&] {
            set(secondRunning);
            // A wait that ends, so that a setWake() that waits for this fails, not hangs.
            if (threadLock.try_lock_for(5s)) {
                secondGotTheLock = true;
                threadLock.unlock();
            }
        });
    });
    // setWake() has swapped in the new function and waits for the previous one's call.
    QElapsedTimer swapping;
    swapping.start();
    while (true) {
        {
            const std::scoped_lock lock(state->mutex);
            if (state->wake != previous)
                break;
        }
        ASSERT_LT(swapping.elapsed(), 5000) << "setWake() never swapped";
        std::this_thread::yield();
    }
    std::thread second([&] { state->post({ [] { }, { } }); });
    ASSERT_TRUE(waitFor(secondRunning));
    set(releaseFirst);
    first.join();
    swapper.join();
    second.join();
    EXPECT_TRUE(secondGotTheLock) << "setWake() waited for the new wake function";
}

TEST(ThreadPorts, ASnapshotShowsItsValuesAndTheirAge)
{
    Server server;
    installIntrospectionTools(server);
    const QString name = uniqueName(QStringLiteral("snapshots"));
    ASSERT_TRUE(server.listenLocal(name));
    LocalClient client(name);
    client.initialize();

    std::atomic<bool> publishing{ true };
    std::atomic<bool> stop{ false };
    std::thread device([&] {
        Snapshot state("test-device", "Device");
        int tick = 0;
        while (!stop) {
            if (publishing)
                state.publish({ { "tick", ++tick }, { "running", true } });
            std::this_thread::sleep_for(2ms);
        }
    });
    ASSERT_TRUE(waitUntil([&] {
        return client
                .callToolText(QStringLiteral("object_inspect"),
                              { { QStringLiteral("object"), QStringLiteral("test-device") } })
                .contains(QStringLiteral("running (dynamic) = true"));
    }));
    const auto age = [&] {
        const QString t = client.callToolText(
                QStringLiteral("object_inspect"),
                { { QStringLiteral("object"), QStringLiteral("test-device") },
                  { QStringLiteral("filter"), QStringLiteral("updatedMsAgo") } });
        const qsizetype at = t.indexOf(QStringLiteral("= "));
        return at < 0 ? -1 : t.mid(at + 2).section(QLatin1Char('\n'), 0, 0).toLongLong();
    };
    publishing = false;
    const qint64 first = age();
    EXPECT_TRUE(waitUntil([&] { return age() > first; })) << first;
    stop = true;
    device.join();
}

TEST(ThreadPorts, PublishingNeverWaitsForAReader)
{
    // While a reader holds the snapshot's lock, publish() returns at once and drops the
    // values; once the lock is free, it publishes again.
    std::atomic<bool> holding{ false };
    std::atomic<bool> release{ false };
    std::atomic<bool> published{ false };
    std::atomic<bool> checked{ false };
    std::shared_ptr<Detail::SnapshotState> shared;
    std::thread publisher([&] {
        Snapshot state("never-waits", "Device");
        shared = Detail::snapshotNamed("never-waits");
        state.publish({ { "i", -1 } }); // nobody holds the lock: published
        std::thread reader([&] {
            const std::scoped_lock lock(shared->mutex);
            holding = true;
            while (!release)
                std::this_thread::sleep_for(1ms);
        });
        while (!holding)
            std::this_thread::yield();
        for (int i = 0; i < 1000; ++i)
            state.publish({ { "i", i } });
        published = true;
        reader.join();
        while (!checked)
            std::this_thread::yield();
        state.publish({ { "i", 1000 } }); // the lock is free again
    });
    // A publish() that waited for the lock would wait for the reader, which waits for this:
    // give it ample time, then let the reader go, so a failure fails rather than hangs.
    const auto until = std::chrono::steady_clock::now() + 5s;
    while (!published && std::chrono::steady_clock::now() < until)
        std::this_thread::sleep_for(1ms);
    const bool returned = published;
    release = true;
    while (!published)
        std::this_thread::sleep_for(1ms);
    const auto valueOf = [&shared] {
        const std::scoped_lock lock(shared->mutex);
        return std::get<std::int64_t>(shared->values.at("i").variant());
    };
    const std::int64_t afterHeld = valueOf(); // the reader has let go; the publisher waits
    checked = true;
    publisher.join();
    ASSERT_TRUE(returned) << "publish() waited for the reader's lock";
    EXPECT_EQ(afterHeld, -1) << "values published while the lock was held were kept";
    EXPECT_EQ(valueOf(), 1000);
}

TEST_F(ThreadPortTest, AQObjectOnAPumpedQThreadIsReachedThroughThePort)
{
    // A QThread whose run() has no event loop, but a port, and a QObject of its own.
    class Loop : public QThread
    {
    public:
        std::atomic<bool> ready{ false }; ///< Its object exists.
        std::atomic<bool> stop{ false }; ///< Ends run().
        std::atomic<WorkerObject *> exposed{ nullptr }; ///< Its object.

    protected:
        void run() override
        {
            ThreadPort port("object-loop");
            WorkerObject object(QStringLiteral("looped"));
            exposed = &object;
            ready = true;
            while (!stop) {
                port.pump();
                QThread::msleep(5);
            }
            exposed = nullptr;
        }
    };
    Loop loop;
    loop.setObjectName(QStringLiteral("object-loop"));
    loop.start();
    ASSERT_TRUE(waitUntil([&] { return loop.ready.load(); }));
    ObjectTree::addRootsProvider(QStringLiteral("test-pumped-object"), [&loop] {
        WorkerObject *o = loop.exposed.load();
        return o ? QObjectList{ o } : QObjectList{ };
    });
    const QString t = client->callToolText(QStringLiteral("object_invoke"),
                                           { { QStringLiteral("object"), QStringLiteral("looped") },
                                             { QStringLiteral("method"), QStringLiteral("bump") },
                                             { QStringLiteral("args"), QJsonArray{ 4 } } });
    EXPECT_EQ(t, QStringLiteral("Invoked bump(int) -> 4"));
    ObjectTree::addRootsProvider(QStringLiteral("test-pumped-object"),
                                 [] { return QObjectList{ }; });
    loop.stop = true;
    loop.wait();
}

TEST_F(ThreadPortTest, APumpedThreadIsFrozenAtItsNextPump)
{
    // app_freeze (design 0063) through the port: what comes after waits for the freeze.
    ServerLimits limits;
    limits.guiResponseTimeout = 5000ms;
    server.setLimits(limits);
    const PumpedThread thread(false);
    constexpr int kMs = 600;
    const QString said =
            resultText(call(QStringLiteral("app_freeze"),
                            { { QStringLiteral("ms"), kMs },
                              { QStringLiteral("object"), QStringLiteral("counter-loop") } }));
    EXPECT_TRUE(said.startsWith(QStringLiteral("Freezing thread pumper for 600 ms, from its next "
                                               "pump()")))
            << said.toStdString();
    QElapsedTimer timer;
    timer.start();
    const QString inspected =
            resultText(call(QStringLiteral("object_inspect"),
                            { { QStringLiteral("object"), QStringLiteral("counter-loop") } }));
    EXPECT_TRUE(inspected.contains(QStringLiteral("count (dynamic) = 0")))
            << inspected.toStdString();
    EXPECT_GE(timer.elapsed() * 2, kMs) << timer.elapsed();
}

TEST_F(ThreadPortTest, ASnapshotsThreadCantBeFrozen)
{
    std::atomic<bool> stop{ false };
    std::atomic<bool> published{ false };
    std::thread device([&] {
        Snapshot state("cold-device", "Device");
        state.publish({ { "tick", 1 } });
        published = true;
        while (!stop)
            std::this_thread::sleep_for(2ms);
    });
    ASSERT_TRUE(waitUntil([&] { return published.load(); }));
    const QJsonObject r = call(QStringLiteral("app_freeze"),
                               { { QStringLiteral("ms"), 100 },
                                 { QStringLiteral("object"), QStringLiteral("cold-device") } });
    EXPECT_TRUE(r.value(QStringLiteral("isError")).toBool());
    EXPECT_TRUE(resultText(r).contains(QStringLiteral("is a snapshot")))
            << resultText(r).toStdString();
    stop = true;
    device.join();
}
