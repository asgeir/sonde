// A thread port woken through a gRPC completion queue (design 0068, <sonde/grpc.h>): a loop
// that waits in Next() and nothing else is woken by an alarm on its queue; wakes coalesce
// into one alarm until its tag has come out; and the shutdown order (stop(), Shutdown(),
// drain) leaves no alarm behind.

#include <sonde/grpc.h>
#include <sonde/introspectiontools.h>
#include <sonde/server.h>

#include "testsupport.h"
#include "threadport_p.h"

#include <gtest/gtest.h>

#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <vector>

using namespace Sonde;
using namespace SondeTest;

namespace {

/// @brief A std::thread whose loop waits in a completion queue's Next() and nothing else,
///        with a CompletionQueuePort and one object, a count. Nothing else is ever put on
///        the queue, so every tag that comes out is the port's alarm or a stray.
class QueueLoop
{
public:
    /// @brief Starts it. With @p gated, the loop waits for open() before its first Next(),
    ///        so wakes made before then find it busy.
    explicit QueueLoop(std::string name, bool gated = false) : m_name(std::move(name))
    {
        m_thread = std::thread([this, gated] { run(gated); });
        std::unique_lock lock(m_mutex);
        m_cv.wait(lock, [this] { return m_port != nullptr; });
    }

    ~QueueLoop()
    {
        if (m_thread.joinable())
            finish();
    }

    QueueLoop(const QueueLoop &) = delete;
    QueueLoop &operator=(const QueueLoop &) = delete;

    /// @brief Lets a gated loop go on to Next().
    void open()
    {
        {
            const std::scoped_lock lock(m_mutex);
            m_open = true;
        }
        m_cv.notify_all();
    }

    /// @brief Stops the port's alarms, as the guide says to before the queue's Shutdown().
    void stop() { m_port->stop(); }

    /// @brief Shuts the queue down, in the documented order, and waits for the loop to have
    ///        drained it and ended the port.
    void finish()
    {
        stop();
        queue.Shutdown();
        open();
        m_thread.join();
    }

    /// @brief The port's state, for posting to it directly as Sonde does.
    std::shared_ptr<Detail::PortState> state() const { return Detail::portNamed(m_name); }

    grpc::CompletionQueue queue; ///< The loop's queue.
    std::atomic<int> count{ 0 }; ///< The object's one value.
    std::atomic<int> alarms{ 0 }; ///< Tags handles() took.
    std::atomic<int> strays{ 0 }; ///< Tags it didn't.
    std::atomic<bool> touchedElsewhere{ false }; ///< The count read or written off the loop.
    std::thread::id id; ///< The loop's thread.

private:
    /// @brief The loop: the port, then Next() until the queue is drained.
    void run(bool gated)
    {
        id = std::this_thread::get_id();
        CompletionQueuePort port(m_name, queue);
        port.addObject({ "Counter", m_name + "-count",
                         [this] {
                             noteThread();
                             return Values{ { "count", count.load() } };
                         },
                         [this](const std::string &name, const Value &value) {
                             noteThread();
                             const auto *i = std::get_if<std::int64_t>(&value.variant());
                             if (name != "count" || i == nullptr)
                                 return false;
                             count = static_cast<int>(*i);
                             return true;
                         } });
        {
            std::unique_lock lock(m_mutex);
            m_port = &port;
            m_cv.notify_all();
            m_cv.wait(lock, [this, gated] { return !gated || m_open; });
        }
        void *tag = nullptr;
        bool ok = false;
        while (queue.Next(&tag, &ok)) {
            if (port.handles(tag))
                ++alarms;
            else
                ++strays;
        }
        // Drained: the port may go now (its destructor asserts that no alarm is left).
    }

    /// @brief Notes a call of the object's functions off the loop's thread.
    void noteThread()
    {
        if (std::this_thread::get_id() != id)
            touchedElsewhere = true;
    }

    std::string m_name; ///< The port's name.
    std::thread m_thread; ///< The loop.
    std::mutex m_mutex; ///< Guards m_port and m_open.
    std::condition_variable m_cv; ///< Signals either.
    CompletionQueuePort *m_port = nullptr; ///< Set once the port exists; it lives until
    ///< the queue is drained.
    bool m_open = false; ///< Whether a gated loop may go on.
};

/// @brief Posts a request to @p loop's port that counts @p ran when it runs on the loop.
void postCounting(QueueLoop &loop, std::atomic<int> &ran)
{
    const auto state = loop.state();
    ASSERT_NE(state, nullptr);
    EXPECT_TRUE(state->post({ [&ran] { ++ran; }, { } }));
}

} // namespace

TEST(GrpcPort, AnIdleLoopIsWokenThroughItsQueue)
{
    // The loop waits in Next() with nothing on its queue: only the port's alarm wakes it.
    Server server;
    installIntrospectionTools(server);
    const QString name = uniqueName(QStringLiteral("grpc"));
    ASSERT_TRUE(server.listenLocal(name));
    LocalClient client(name);
    client.initialize();

    QueueLoop loop("idle-queue");
    loop.count = 7;
    const QString inspected = resultText(
            client.callTool(QStringLiteral("object_inspect"),
                            { { QStringLiteral("object"), QStringLiteral("idle-queue-count") } }));
    EXPECT_TRUE(inspected.contains(QStringLiteral("count (dynamic) = 7")))
            << inspected.toStdString();

    const QString set = resultText(
            client.callTool(QStringLiteral("object_set"),
                            { { QStringLiteral("object"), QStringLiteral("idle-queue-count") },
                              { QStringLiteral("property"), QStringLiteral("count") },
                              { QStringLiteral("value"), 5 } }));
    EXPECT_TRUE(set.endsWith(QStringLiteral("count = 5"))) << set.toStdString();
    EXPECT_EQ(loop.count.load(), 5);

    loop.finish();
    EXPECT_GE(loop.alarms.load(), 1);
    EXPECT_EQ(loop.strays.load(), 0);
    EXPECT_FALSE(loop.touchedElsewhere.load());
}

TEST(GrpcPort, WakesWhileTheLoopIsBusySetOneAlarm)
{
    // Requests from several threads while the loop hasn't reached Next(): the first wake
    // sets the alarm, and the rest find it set (a second Set() on a set alarm aborts in
    // gRPC). Its one tag then runs them all, in one pump.
    QueueLoop loop("busy-queue", true);
    std::atomic<int> ran{ 0 };
    std::vector<std::thread> posters;
    for (int i = 0; i < 4; ++i) {
        posters.emplace_back([&] {
            for (int j = 0; j < 5; ++j)
                postCounting(loop, ran);
        });
    }
    for (std::thread &t : posters)
        t.join();
    EXPECT_EQ(ran.load(), 0);

    loop.open();
    ASSERT_TRUE(waitUntil([&] { return ran.load() == 20; })) << ran.load() << " of 20 ran";
    loop.finish();
    EXPECT_EQ(loop.alarms.load(), 1);
    EXPECT_EQ(loop.strays.load(), 0);
}

TEST(GrpcPort, TheAlarmIsSetAgainOnceItsTagHasComeOut)
{
    // One request at a time, each once the last has run: each needs an alarm of its own,
    // from the same grpc::Alarm, set again after its tag came out.
    QueueLoop loop("again-queue");
    std::atomic<int> ran{ 0 };
    for (int i = 1; i <= 3; ++i) {
        postCounting(loop, ran);
        ASSERT_TRUE(waitUntil([&] { return ran.load() == i; })) << "request " << i;
    }
    loop.finish();
    EXPECT_EQ(loop.alarms.load(), 3);
    EXPECT_EQ(loop.strays.load(), 0);
}

TEST(GrpcPort, ARequestThatComesInWhileThePortPumpsSetsTheNextAlarm)
{
    // A pump runs only what had come in when it began. A request that comes in during it
    // must set the next alarm: the alarm counts as out once its tag has come out, not once
    // the pump has finished, or that request would wait for an unrelated wake.
    QueueLoop loop("pumping-queue");
    const auto state = loop.state();
    ASSERT_NE(state, nullptr);
    std::atomic<bool> secondRan{ false };
    EXPECT_TRUE(state->post({ [&] { state->post({ [&] { secondRan = true; }, { } }); }, { } }));
    EXPECT_TRUE(waitUntil([&] { return secondRan.load(); }))
            << "a request that came in during a pump never ran";
    loop.finish();
    EXPECT_EQ(loop.alarms.load(), 2);
}

TEST(GrpcPort, AnAlarmSetBeforeStopComesOutInTheDrain)
{
    // A request while the loop is busy sets the alarm; the queue is then shut down before
    // the loop reaches Next(). The alarm's tag still comes out, in the drain, and runs it.
    QueueLoop loop("draining-queue", true);
    std::atomic<int> ran{ 0 };
    postCounting(loop, ran);
    loop.finish(); // stop(), Shutdown(), open, drain
    EXPECT_EQ(ran.load(), 1);
    EXPECT_EQ(loop.alarms.load(), 1);
    EXPECT_EQ(loop.strays.load(), 0);
}

TEST(GrpcPort, NoAlarmIsSetAfterStop)
{
    // After stop() a request sets no alarm, so it can't land on a queue that is shutting
    // down: it waits, and fails when the port ends.
    QueueLoop loop("stopped-queue");
    loop.stop();
    std::atomic<int> ran{ 0 };
    std::atomic<bool> dropped{ false };
    const auto state = loop.state();
    ASSERT_NE(state, nullptr);
    EXPECT_TRUE(state->post({ [&ran] { ++ran; }, [&dropped] { dropped = true; } }));
    loop.finish();
    EXPECT_EQ(loop.alarms.load(), 0);
    EXPECT_EQ(ran.load(), 0);
    EXPECT_TRUE(dropped.load());
}
