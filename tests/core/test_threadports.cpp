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

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <stdexcept>
#include <cstddef>
#include <limits>
#include <map>
#include <string_view>
#include <mutex>
#include <optional>
#include <thread>

using namespace Sonde;
using namespace SondeTest;
using namespace std::chrono_literals;

// The no-rtti CI job builds everything without exceptions: there is nothing to throw, and
// Sonde catches nothing (design 0102).
#if defined(__cpp_exceptions) || defined(_CPPUNWIND)
#  define SONDE_TEST_EXCEPTIONS 1
#else
#  define SONDE_TEST_EXCEPTIONS 0
#endif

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

/// @brief A std::thread with a port, "scripted", that runs what a test hands it on its own
///        thread, and pumps every few ms. With removeWhenAsked set, it removes that object
///        as soon as a request has reached the port, before it pumps it.
class ScriptedThread
{
public:
    ScriptedThread() : m_thread([this] { run(); })
    {
        std::unique_lock lock(m_mutex);
        m_cv.wait(lock, [this] { return m_port != nullptr; });
    }
    ~ScriptedThread()
    {
        {
            const std::scoped_lock lock(m_mutex);
            m_stop = true;
        }
        m_cv.notify_all();
        m_thread.join();
    }
    ScriptedThread(const ScriptedThread &) = delete;
    ScriptedThread &operator=(const ScriptedThread &) = delete;

    /// @brief Runs @p task on the thread, with its port, and waits for it.
    void onThread(const std::function<void(ThreadPort &)> &task)
    {
        std::unique_lock lock(m_mutex);
        m_task = task;
        m_cv.notify_all();
        m_cv.wait(lock, [this] { return !m_task; });
    }

    /// @brief With @p held, it doesn't pump until called again without. Returns once no pump
    ///        is under way: one that had passed the check before would still take a request
    ///        sent after this returns.
    void holdPumps(bool held)
    {
        std::unique_lock lock(m_mutex);
        m_held = held;
        m_cv.wait(lock, [this] { return !m_pumping; });
    }

    /// @brief Removes @p id once a request is waiting, before pumping it. Pumps first, on
    ///        the thread: a walk of the tree posts a refresh of the port's objects, and a
    ///        refresh left from an earlier call would otherwise count as the request.
    void removeWhenAsked(PortObjectId id)
    {
        onThread([this, id](ThreadPort &port) {
            port.pump();
            m_removeWhenAsked = id; // the thread holds m_mutex while it runs a task
        });
    }

private:
    /// @brief The thread: runs tasks, and pumps.
    void run()
    {
        ThreadPort port("scripted");
        const auto state = Detail::portNamed("scripted");
        {
            const std::scoped_lock lock(m_mutex);
            m_port = &port;
        }
        m_cv.notify_all();
        std::unique_lock lock(m_mutex);
        while (!m_stop) {
            m_cv.wait_for(lock, 5ms, [this] { return m_stop || m_task; });
            if (m_task) {
                m_task(port);
                m_task = nullptr;
                m_cv.notify_all();
            }
            if (m_removeWhenAsked) {
                // Armed, it doesn't pump until a request has come: a request that came
                // between a check and the pump would be answered with the object still there.
                if (state->pending.load() == 0)
                    continue;
                port.removeObject(*m_removeWhenAsked);
                m_removeWhenAsked.reset();
            }
            if (m_held)
                continue;
            m_pumping = true;
            lock.unlock();
            port.pump();
            lock.lock();
            m_pumping = false;
            m_cv.notify_all();
        }
    }

    std::mutex m_mutex; ///< Guards what follows.
    std::condition_variable m_cv; ///< A task, done, a pump ended, or stop.
    std::function<void(ThreadPort &)> m_task; ///< To run on the thread.
    std::optional<PortObjectId> m_removeWhenAsked; ///< To remove at the next request.
    ThreadPort *m_port = nullptr; ///< Set once the port is up.
    bool m_held = false; ///< holdPumps().
    bool m_pumping = false; ///< Between the check of m_held and the pump's end.
    bool m_stop = false; ///< The destructor was called.
    std::thread m_thread; ///< The thread.
};

/// @brief A port method that runs until the test lets it end (design 0174).
class Gate
{
public:
    /// @brief The method: notes that it started, and waits to be opened; then returns 1.
    Value run()
    {
        std::unique_lock lock(m_mutex);
        m_started = true;
        m_cv.notify_all();
        // Never forever: a failed test opens it with its destructor, or not at all.
        m_cv.wait_for(lock, 30s, [this] { return m_open; });
        m_finished = true;
        m_cv.notify_all();
        return { 1 };
    }
    /// @brief Waits until it has started. @return false after 10 s.
    bool waitStarted()
    {
        std::unique_lock lock(m_mutex);
        return m_cv.wait_for(lock, 10s, [this] { return m_started; });
    }
    /// @brief Lets it end, and waits until it has. @return false after 10 s.
    bool open()
    {
        std::unique_lock lock(m_mutex);
        m_open = true;
        m_cv.notify_all();
        return m_cv.wait_for(lock, 10s, [this] { return m_finished; });
    }

private:
    std::mutex m_mutex; ///< Guards what follows.
    std::condition_variable m_cv; ///< Started, opened or finished.
    bool m_started = false; ///< run() was called.
    bool m_open = false; ///< open() was called.
    bool m_finished = false; ///< run() is returning.
};

/// @brief A port object of class "Item" called @p name, with one value, "n".
PortObject item(const std::string &name, int n)
{
    return { "Item", name, [n] { return Values{ { "n", n } }; } };
}

/// @brief The id ("@0x...") that @p tree gives the object named @p name, or "".
QString idIn(const QString &tree, const QString &name)
{
    for (const QString &line : tree.split(QLatin1Char('\n'))) {
        const QString t = line.trimmed();
        if (t.contains(QLatin1Char('#') + name) && t.startsWith(QLatin1Char('@')))
            return t.section(QLatin1Char(' '), 0, 0);
    }
    return { };
}

/// @brief A server with the introspection tools, and a client.
class ThreadPortTest : public ::testing::Test
{
protected:
    /// @brief Listens, with a limit for a thread to answer that only a hang reaches: a test
    ///        of a call that should be answered mustn't race a slow runner. A test of the
    ///        limit itself sets a short one (limitTo()).
    void SetUp() override
    {
        limitTo(30s);
        installIntrospectionTools(server);
        name = uniqueName(QStringLiteral("ports"));
        ASSERT_TRUE(server.listenLocal(name));
        client = std::make_unique<LocalClient>(name);
        client->initialize();
    }

    /// @brief Gives a thread @p limit to answer a request, and one it started @p runLimit
    ///        to finish (design 0174).
    void limitTo(std::chrono::milliseconds limit, std::chrono::milliseconds runLimit = 30s)
    {
        ServerLimits limits;
        limits.guiResponseTimeout = limit;
        limits.blockedCallTimeout = runLimit;
        server.setLimits(limits);
    }

    /// @brief Calls object_invoke of "wait" on "gated", on @p thread, with @p meta, and returns
    ///        the request's id once @p gate has started. Deterministic for any limit: the
    ///        thread holds its pumps until the request is posted, and the limits' timers, which
    ///        run in this thread's loop, can't run from then until the method has started.
    int startGated(ScriptedThread &thread, Gate &gate, const QJsonObject &meta = { })
    {
        const auto port = Detail::portNamed("scripted");
        thread.holdPumps(true);
        QJsonObject params{ { QStringLiteral("name"), QStringLiteral("object_invoke") },
                            { QStringLiteral("arguments"),
                              QJsonObject{
                                      { QStringLiteral("object"), QStringLiteral("gated") },
                                      { QStringLiteral("method"), QStringLiteral("wait") } } } };
        if (!meta.isEmpty())
            params.insert(QStringLiteral("_meta"), meta);
        const int id = client->sendRequest(QStringLiteral("tools/call"), params);
        QElapsedTimer waited;
        waited.start();
        while (port->pending.load() == 0 && waited.elapsed() < 10000)
            QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
        thread.holdPumps(false);
        EXPECT_TRUE(gate.waitStarted());
        return id;
    }

    /// @brief Adds port object "gated", whose method "wait" runs @p gate, on @p thread.
    static void addGated(ScriptedThread &thread, Gate &gate)
    {
        thread.onThread([&gate](ThreadPort &port) {
            port.addObject({ "Worker",
                             "gated",
                             [] { return Values{ }; },
                             { },
                             { },
                             { { "wait", { }, [&gate](const Values &) { return gate.run(); } } } });
        });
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

TEST(ThreadPorts, AValueIsMadeFromEveryIntegerTypeAndAStringView)
{
    // Each of these was ambiguous, or had no conversion, before design 0102.
    const auto integer = [](const Value &v) { return std::get<std::int64_t>(v.variant()); };
    EXPECT_EQ(integer(std::size_t{ 3 }), 3);
    EXPECT_EQ(integer(std::uint64_t{ 4 }), 4);
    EXPECT_EQ(integer(std::uint32_t{ 5 }), 5);
    EXPECT_EQ(integer(std::uint16_t{ 6 }), 6);
    EXPECT_EQ(integer(std::uint8_t{ 7 }), 7);
    EXPECT_EQ(integer(std::int8_t{ -8 }), -8);
    EXPECT_EQ(integer(short{ -9 }), -9);
    EXPECT_EQ(integer(std::int64_t{ -10 }), -10);
    EXPECT_EQ(integer(static_cast<unsigned long>(11)), 11);
    EXPECT_EQ(integer(static_cast<unsigned long long>(12)), 12);
    EXPECT_EQ(integer('A'), 65);
    EXPECT_TRUE(std::get<bool>(Value(true).variant()));
    EXPECT_EQ(integer(std::numeric_limits<std::int64_t>::max()),
              std::numeric_limits<std::int64_t>::max());
    // Above INT64_MAX: exact, as a string.
    EXPECT_EQ(std::get<std::string>(Value(std::numeric_limits<std::uint64_t>::max()).variant()),
              "18446744073709551615");
    EXPECT_EQ(std::get<std::string>(Value(std::string_view("view")).variant()), "view");
    EXPECT_EQ(std::get<std::string>(Value(std::string("string")).variant()), "string");
    EXPECT_EQ(std::get<std::string>(Value("literal").variant()), "literal");
    // As a service writes them, in a Values list.
    const std::string_view name = "queue";
    const Values values{ { "queued", std::size_t{ 2 } },
                         { "bytes", std::uint64_t{ 9 } },
                         { "name", name } };
    EXPECT_EQ(values.size(), 3U);
}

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
    EXPECT_TRUE(inspected.contains(QStringLiteral("count = 7"))) << inspected.toStdString();

    const QString set =
            resultText(call(QStringLiteral("object_set"),
                            { { QStringLiteral("object"), QStringLiteral("counter-loop") },
                              { QStringLiteral("property"), QStringLiteral("count") },
                              { QStringLiteral("value"), 5 } }));
    EXPECT_TRUE(set.endsWith(QStringLiteral("count = 5"))) << set.toStdString();
    EXPECT_EQ(thread.count.load(), 5);
    EXPECT_FALSE(thread.touchedElsewhere.load());
}

TEST_F(ThreadPortTest, AWriteThePortRefusesSaysThePortRefusedIt)
{
    // From Mote: object_set on a port object answered only "couldn't set 'following'", which
    // left the agent to guess whether Sonde or the application said no.
    PumpedThread thread(false);
    thread.count = 3;
    const QJsonObject r = call(QStringLiteral("object_set"),
                               { { QStringLiteral("object"), QStringLiteral("counter-loop") },
                                 { QStringLiteral("property"), QStringLiteral("count") },
                                 { QStringLiteral("value"), QStringLiteral("many") } });
    ASSERT_TRUE(r.value(QStringLiteral("isError")).toBool()) << resultText(r).toStdString();
    EXPECT_TRUE(resultText(r).contains(
            QStringLiteral("couldn't set 'count': its port refused it (its write function "
                           "returned false); throw from it to say why")))
            << resultText(r).toStdString();
    EXPECT_EQ(thread.count.load(), 3);
}

TEST_F(ThreadPortTest, APortObjectSaysWhichValuesCanBeSetAndWhyNot)
{
    // Design 0187, from Mote: sight.following looked settable, and a refused write said only
    // that the port refused it.
    ScriptedThread thread;
    const auto range = std::make_shared<std::int64_t>(5);
    const auto writes = std::make_shared<int>(0);
    thread.onThread([range, writes](ThreadPort &port) {
        PortObject sight{ "Sight", "sight",
                          [range] { return Values{ { "following", 3 }, { "range", *range } }; } };
        sight.write = [range, writes](const std::string &key, const Value &v) {
            ++*writes;
            const std::int64_t n = std::get<std::int64_t>(v.variant());
#if SONDE_TEST_EXCEPTIONS
            if (n > 20)
                throw std::invalid_argument("it takes a number from 0 to 20");
#endif
            if (key != "range" || n < 0)
                return false;
            *range = n;
            return true;
        };
        sight.settable = { "range" };
        port.addObject(sight);
        port.addObject({ "Stats", "stats", [] { return Values{ { "frames", 9 } }; } });
    });
    const auto set = [this](const QString &object, const QString &property, int value) {
        return call(QStringLiteral("object_set"),
                    { { QStringLiteral("object"), object },
                      { QStringLiteral("property"), property },
                      { QStringLiteral("value"), value } });
    };

    // object_inspect marks the value that can't be set, in its text and its data.
    const QString inspected =
            resultText(call(QStringLiteral("object_inspect"),
                            { { QStringLiteral("object"), QStringLiteral("sight") } }));
    EXPECT_TRUE(inspected.contains(QStringLiteral("following = 3 (read-only)")))
            << inspected.toStdString();
    EXPECT_TRUE(inspected.contains(QStringLiteral("range = 5")));
    EXPECT_FALSE(inspected.contains(QStringLiteral("range = 5 (read-only)")))
            << inspected.toStdString();
    const QJsonObject data =
            client->callToolWithMeta(QStringLiteral("object_inspect"),
                                     { { QStringLiteral("object"), QStringLiteral("sight") } },
                                     { { QStringLiteral("sonde/structured"), true } });
    const QJsonArray properties = data.value(QStringLiteral("structuredContent"))
                                          .toObject()
                                          .value(QStringLiteral("properties"))
                                          .toArray();
    std::map<QString, bool> writable;
    for (const auto &p : properties) {
        writable[p.toObject().value(QStringLiteral("name")).toString()] =
                p.toObject().value(QStringLiteral("writable")).toBool();
    }
    EXPECT_FALSE(writable[QStringLiteral("following")]);
    EXPECT_TRUE(writable[QStringLiteral("range")]);
    // So does asking for one value.
    const QString one = resultText(
            call(QStringLiteral("object_inspect"),
                 { { QStringLiteral("object"), QStringLiteral("sight") },
                   { QStringLiteral("properties"), QJsonArray{ QStringLiteral("following") } } }));
    EXPECT_TRUE(one.contains(QStringLiteral("following = 3 (read-only)"))) << one.toStdString();

    // Sonde refuses it, naming what can be set, without calling the write function.
    const QJsonObject following = set(QStringLiteral("sight"), QStringLiteral("following"), 0);
    EXPECT_TRUE(following.value(QStringLiteral("isError")).toBool());
    EXPECT_TRUE(resultText(following).endsWith(
            QStringLiteral("Sight#sight.following is read-only: it can set range")))
            << resultText(following).toStdString();
    EXPECT_EQ(*writes, 0);

    // A value that can be set.
    EXPECT_FALSE(set(QStringLiteral("sight"), QStringLiteral("range"), 8)
                         .value(QStringLiteral("isError"))
                         .toBool());
    EXPECT_EQ(*range, 8);
#if SONDE_TEST_EXCEPTIONS
    // A throw is its reason.
    const QJsonObject far = set(QStringLiteral("sight"), QStringLiteral("range"), 99);
    EXPECT_TRUE(far.value(QStringLiteral("isError")).toBool());
    EXPECT_TRUE(resultText(far).endsWith(
            QStringLiteral("Sight#sight couldn't set 'range': it takes a number from 0 to 20")))
            << resultText(far).toStdString();
    EXPECT_EQ(*range, 8);
#endif

    // Without a write function, every value is read-only.
    const QString stats =
            resultText(call(QStringLiteral("object_inspect"),
                            { { QStringLiteral("object"), QStringLiteral("stats") } }));
    EXPECT_TRUE(stats.contains(QStringLiteral("frames = 9 (read-only)"))) << stats.toStdString();
    const QJsonObject frames = set(QStringLiteral("stats"), QStringLiteral("frames"), 1);
    EXPECT_TRUE(resultText(frames).endsWith(
            QStringLiteral("Stats#stats has no write function: its values are read-only")))
            << resultText(frames).toStdString();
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
    EXPECT_TRUE(inspected.contains(QStringLiteral("count = 3"))) << inspected.toStdString();
    EXPECT_FALSE(thread.touchedElsewhere.load());
}

TEST_F(ThreadPortTest, AThreadThatDoesntPumpFailsClearly)
{
    limitTo(300ms);
    const PumpedThread thread(false, false);
    const QJsonObject r = call(QStringLiteral("object_inspect"),
                               { { QStringLiteral("object"), QStringLiteral("counter-loop") } });
    EXPECT_TRUE(r.value(QStringLiteral("isError")).toBool());
    EXPECT_TRUE(resultText(r).contains(QStringLiteral("didn't pump its port within 0.3 s")))
            << resultText(r).toStdString();
}

TEST_F(ThreadPortTest, ARequestTheCallGaveUpOnNeverRuns)
{
    limitTo(300ms);
    PumpedThread thread(false, false);
    thread.count = 2;
    const QJsonObject r = call(QStringLiteral("object_set"),
                               { { QStringLiteral("object"), QStringLiteral("counter-loop") },
                                 { QStringLiteral("property"), QStringLiteral("count") },
                                 { QStringLiteral("value"), 5 } });
    ASSERT_TRUE(r.value(QStringLiteral("isError")).toBool()) << resultText(r).toStdString();
    EXPECT_TRUE(resultText(r).contains(QStringLiteral("dropped and won't run later")))
            << resultText(r).toStdString();
    // The ended call's context goes with the next turn of the loop.
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    // When the thread pumps, the request it was given is dropped: a retry of a write, or of a
    // method with side effects, doesn't do it twice. Nor does anything answer the ended call.
    const auto port = Detail::portNamed("pumper");
    ASSERT_NE(port, nullptr);
    limitTo(30s);
    thread.startPumping();
    ASSERT_TRUE(waitUntil([&] { return port->pending.load() == 0; }));
    QCoreApplication::sendPostedEvents();
    QCoreApplication::processEvents();
    EXPECT_EQ(thread.count.load(), 2);
    const QString inspected =
            resultText(call(QStringLiteral("object_inspect"),
                            { { QStringLiteral("object"), QStringLiteral("counter-loop") } }));
    EXPECT_TRUE(inspected.contains(QStringLiteral("count = 2"))) << inspected.toStdString();
}

TEST_F(ThreadPortTest, AStartedRequestRunsOnPastThePumpLimit)
{
    // Design 0174: the limit is for the thread to pump; once it has, the request may take
    // as long as it needs.
    limitTo(300ms);
    ScriptedThread thread;
    Gate gate;
    addGated(thread, gate);
    const int id = startGated(thread, gate);
    QElapsedTimer ran;
    ran.start();
    while (ran.elapsed() < 600) // past the limit, with its timer run
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
    EXPECT_FALSE(client->hasResponse(id));
    ASSERT_TRUE(gate.open());
    const QJsonObject r = client->waitForResponse(id).value(QStringLiteral("result")).toObject();
    EXPECT_FALSE(r.value(QStringLiteral("isError")).toBool()) << resultText(r).toStdString();
    EXPECT_EQ(resultText(r), QStringLiteral("Invoked wait -> 1"));
}

TEST_F(ThreadPortTest, ARequestThatRunsPastTheRunLimitIsAnsweredAndGoesOn)
{
    limitTo(30s, 300ms);
    ScriptedThread thread;
    Gate gate;
    addGated(thread, gate);
    const int id = startGated(thread, gate);
    const QJsonObject r = client->waitForResponse(id).value(QStringLiteral("result")).toObject();
    EXPECT_TRUE(r.value(QStringLiteral("isError")).toBool()) << resultText(r).toStdString();
    EXPECT_TRUE(resultText(r).contains(
            QStringLiteral(" Worker#gated's request has run on thread scripted for ")))
            << resultText(r).toStdString();
    EXPECT_TRUE(resultText(r).contains(QStringLiteral("and goes on: it can't be stopped from "
                                                      "here. Don't repeat it")))
            << resultText(r).toStdString();
    // It goes on, and ends; its result is dropped, as the answer said.
    ASSERT_TRUE(gate.open());
    const QString inspected =
            resultText(call(QStringLiteral("object_inspect"),
                            { { QStringLiteral("object"), QStringLiteral("gated") } }));
    EXPECT_TRUE(inspected.contains(QStringLiteral("Worker"))) << inspected.toStdString();
    EXPECT_FALSE(client->hasResponse(id));
}

TEST_F(ThreadPortTest, ARunningRequestSendsProgress)
{
    limitTo(30s, 600ms); // progress every 100 ms
    ScriptedThread thread;
    Gate gate;
    addGated(thread, gate);
    const qsizetype before = client->notifications().size();
    const int id = startGated(thread, gate, { { QStringLiteral("progressToken"), 7 } });
    // The answer comes at the limit, after progress: the method waits for the test.
    const QJsonObject r = client->waitForResponse(id).value(QStringLiteral("result")).toObject();
    EXPECT_TRUE(r.value(QStringLiteral("isError")).toBool()) << resultText(r).toStdString();
    ASSERT_TRUE(gate.open());
    QList<double> progress;
    for (qsizetype i = before; i < client->notifications().size(); ++i) {
        const QJsonObject n = client->notifications().at(i);
        if (n.value(QStringLiteral("method")) != QStringLiteral("notifications/progress"))
            continue;
        const QJsonObject p = n.value(QStringLiteral("params")).toObject();
        EXPECT_EQ(p.value(QStringLiteral("progressToken")).toInt(), 7);
        EXPECT_TRUE(p.value(QStringLiteral("message"))
                            .toString()
                            .startsWith(QStringLiteral("Running on thread scripted for ")))
                << p.value(QStringLiteral("message")).toString().toStdString();
        progress << p.value(QStringLiteral("progress")).toDouble();
    }
    ASSERT_FALSE(progress.isEmpty());
    EXPECT_TRUE(std::is_sorted(progress.begin(), progress.end()));
    EXPECT_EQ(std::adjacent_find(progress.begin(), progress.end()), progress.end());
}

TEST_F(ThreadPortTest, ACallWaitingBehindARunningRequestNamesIt)
{
    limitTo(300ms);
    ScriptedThread thread;
    Gate gate;
    addGated(thread, gate);
    const int first = startGated(thread, gate);
    const QJsonObject r = call(QStringLiteral("object_inspect"),
                               { { QStringLiteral("object"), QStringLiteral("gated") } });
    EXPECT_TRUE(r.value(QStringLiteral("isError")).toBool()) << resultText(r).toStdString();
    EXPECT_TRUE(resultText(r).contains(
            QStringLiteral(" Worker#gated is shown by thread scripted, which is still running "
                           "object_invoke of wait on ")))
            << resultText(r).toStdString();
    EXPECT_TRUE(resultText(r).endsWith(QStringLiteral(
            "and didn't pump its port within 0.3 s. The request was dropped and won't run later.")))
            << resultText(r).toStdString();
    ASSERT_TRUE(gate.open());
    const QJsonObject done =
            client->waitForResponse(first).value(QStringLiteral("result")).toObject();
    EXPECT_EQ(resultText(done), QStringLiteral("Invoked wait -> 1"));
}

TEST_F(ThreadPortTest, APortObjectShowsItsOwnValuesAndNothingOfQObject)
{
    // Design 0165: what Sonde holds it in isn't shown, nor taken.
    installSignalTools(server);
    PumpedThread thread(false);
    thread.count = 7;
    const QString inspected =
            resultText(call(QStringLiteral("object_inspect"),
                            { { QStringLiteral("object"), QStringLiteral("counter-loop") } }));
    EXPECT_TRUE(inspected.contains(QStringLiteral("\n  count = 7"))) << inspected.toStdString();
    EXPECT_FALSE(inspected.contains(QStringLiteral("objectName"))) << inspected.toStdString();
    EXPECT_FALSE(inspected.contains(QStringLiteral("(dynamic)"))) << inspected.toStdString();

    const QString one =
            resultText(call(QStringLiteral("object_inspect"),
                            { { QStringLiteral("object"), QStringLiteral("counter-loop") },
                              { QStringLiteral("property"), QStringLiteral("count") } }));
    EXPECT_TRUE(one.startsWith(QStringLiteral("count: number"))) << one.toStdString();
    // A path may start with "/", as a QObject's may.
    const QString slashed =
            resultText(call(QStringLiteral("object_inspect"),
                            { { QStringLiteral("object"), QStringLiteral("counter-loop") },
                              { QStringLiteral("property"), QStringLiteral("/count") } }));
    EXPECT_TRUE(slashed.startsWith(QStringLiteral("count: number"))) << slashed.toStdString();

    const QString notOne = QStringLiteral("has no property 'objectName': its properties are count");
    // QObject's objectName, and a name the object's write function doesn't take.
    for (const QJsonObject &args :
         { QJsonObject{ { QStringLiteral("property"), QStringLiteral("objectName") } },
           QJsonObject{ { QStringLiteral("property"), QStringLiteral("objectName") },
                        { QStringLiteral("value"), QStringLiteral("x") } },
           QJsonObject{ { QStringLiteral("property"), QStringLiteral("size") },
                        { QStringLiteral("value"), 3 } } }) {
        QJsonObject withObject = args;
        withObject.insert(QStringLiteral("object"), QStringLiteral("counter-loop"));
        const QJsonObject r =
                call(args.contains(QStringLiteral("value")) ? QStringLiteral("object_set")
                                                            : QStringLiteral("object_inspect"),
                     withObject);
        EXPECT_TRUE(r.value(QStringLiteral("isError")).toBool()) << resultText(r).toStdString();
        EXPECT_TRUE(resultText(r).contains(args.value(QStringLiteral("property")).toString()
                                                           == QStringLiteral("size")
                                                   ? QStringLiteral("has no property 'size': its "
                                                                    "properties are count")
                                                   : notOne))
                << resultText(r).toStdString();
    }

    const QJsonObject watched =
            call(QStringLiteral("signal_watch"),
                 { { QStringLiteral("object"), QStringLiteral("counter-loop") },
                   { QStringLiteral("signal"), QStringLiteral("objectNameChanged") } });
    EXPECT_TRUE(watched.value(QStringLiteral("isError")).toBool());
    EXPECT_TRUE(resultText(watched).contains(QStringLiteral("which has no signals: wait for one of "
                                                            "its values with state_wait")))
            << resultText(watched).toStdString();
}

TEST_F(ThreadPortTest, ADiffReadsAPortObjectOnItsThreadFirst)
{
    // Design 0165: a value changed on the thread, which nothing told Sonde of, is compared
    // as it is now, not as a walk last found it.
    installStateTools(server);
    PumpedThread thread(true);
    thread.count = 1;
    const QJsonObject snapshot =
            call(QStringLiteral("state_snapshot"),
                 { { QStringLiteral("root"), QStringLiteral("counter-loop") } });
    ASSERT_FALSE(snapshot.value(QStringLiteral("isError")).toBool())
            << resultText(snapshot).toStdString();
    EXPECT_EQ(snapshot.value(QStringLiteral("structuredContent"))
                      .toObject()
                      .value(QStringLiteral("values"))
                      .toInt(),
              1);
    thread.count = 4;
    const QString diff = resultText(call(QStringLiteral("state_diff"),
                                         { { QStringLiteral("from"), QStringLiteral("s1") } }));
    EXPECT_TRUE(diff.contains(QStringLiteral("count 1 -> 4"))) << diff.toStdString();
    EXPECT_FALSE(thread.touchedElsewhere.load());
}

TEST_F(ThreadPortTest, ASnapshotOfAThreadThatDoesntPumpSaysSo)
{
    installStateTools(server);
    limitTo(300ms);
    const PumpedThread thread(false, false);
    const QJsonObject r = call(QStringLiteral("state_snapshot"),
                               { { QStringLiteral("root"), QStringLiteral("counter-loop") } });
    EXPECT_FALSE(r.value(QStringLiteral("isError")).toBool()) << resultText(r).toStdString();
    EXPECT_TRUE(resultText(r).contains(QStringLiteral(
            "Thread pumper didn't pump within the response time: its port objects are as last "
            "read.")))
            << resultText(r).toStdString();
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

TEST_F(ThreadPortTest, RemovingAnObjectLeavesTheOthersAndTheirIds)
{
    ScriptedThread thread;
    PortObjectId b;
    thread.onThread([&b](ThreadPort &port) {
        port.addObject(item("a", 1));
        b = port.addObject(item("b", 2));
        port.addObject(item("c", 3));
    });
    const QString before = resultText(call(QStringLiteral("object_tree"), { }));
    const QString c = idIn(before, QStringLiteral("c"));
    const QString oldB = idIn(before, QStringLiteral("b"));
    ASSERT_FALSE(c.isEmpty()) << before.toStdString();
    ASSERT_FALSE(oldB.isEmpty()) << before.toStdString();

    thread.onThread([b](ThreadPort &port) { port.removeObject(b); });
    const QString after = resultText(call(QStringLiteral("object_tree"), { }));
    EXPECT_TRUE(idIn(after, QStringLiteral("b")).isEmpty()) << after.toStdString();
    EXPECT_EQ(idIn(after, QStringLiteral("c")), c) << after.toStdString();
    EXPECT_FALSE(idIn(after, QStringLiteral("a")).isEmpty());
    const QJsonObject gone =
            call(QStringLiteral("object_inspect"), { { QStringLiteral("object"), oldB } });
    EXPECT_TRUE(gone.value(QStringLiteral("isError")).toBool()) << resultText(gone).toStdString();

    // An object added in the slot b had gets an id of its own, and so does its stand-in.
    PortObjectId d;
    thread.onThread([&d](ThreadPort &port) { d = port.addObject(item("d", 4)); });
    EXPECT_NE(d, b);
    const QString later = resultText(call(QStringLiteral("object_tree"), { }));
    EXPECT_NE(idIn(later, QStringLiteral("d")), oldB) << later.toStdString();
    const QString inspected =
            resultText(call(QStringLiteral("object_inspect"),
                            { { QStringLiteral("object"), QStringLiteral("d") } }));
    EXPECT_TRUE(inspected.contains(QStringLiteral("n = 4"))) << inspected.toStdString();

    // An id that isn't the port's, or names nothing, is ignored.
    thread.onThread([b](ThreadPort &port) {
        port.removeObject(b);
        port.removeObject(PortObjectId());
    });
    EXPECT_FALSE(idIn(resultText(call(QStringLiteral("object_tree"), { })), QStringLiteral("d"))
                         .isEmpty());
}

TEST_F(ThreadPortTest, ARemovedObjectsFunctionsAreGoneWhenRemoveReturns)
{
    ScriptedThread thread;
    auto held = std::make_shared<int>(1);
    const std::weak_ptr<int> watch = held;
    PortObjectId id;
    thread.onThread([&id, held](ThreadPort &port) {
        id = port.addObject({ "Item", "holder", [held] { return Values{ { "n", *held } }; } });
    });
    held.reset();
    // The tree has read it, so Sonde has had its functions in hand.
    (void)call(QStringLiteral("object_inspect"),
               { { QStringLiteral("object"), QStringLiteral("holder") } });
    bool expiredOnReturn = false;
    thread.onThread([&](ThreadPort &port) {
        port.removeObject(id);
        expiredOnReturn = watch.expired();
    });
    EXPECT_TRUE(expiredOnReturn);
}

TEST_F(ThreadPortTest, ARequestForAnObjectRemovedBeforeThePumpFails)
{
    ScriptedThread thread;
    PortObjectId id;
    thread.onThread([&id](ThreadPort &port) { id = port.addObject(item("leaving", 1)); });
    const QString spec =
            idIn(resultText(call(QStringLiteral("object_tree"), { })), QStringLiteral("leaving"));
    ASSERT_FALSE(spec.isEmpty());
    thread.removeWhenAsked(id);
    const QJsonObject r =
            call(QStringLiteral("object_inspect"), { { QStringLiteral("object"), spec } });
    EXPECT_TRUE(r.value(QStringLiteral("isError")).toBool());
    EXPECT_TRUE(resultText(r).contains(QStringLiteral("removed"))) << resultText(r).toStdString();
}

TEST_F(ThreadPortTest, WhatAPortObjectsFunctionsThrowDoesntReachTheThread)
{
#if !SONDE_TEST_EXCEPTIONS
    GTEST_SKIP() << "Built without exceptions: nothing can throw";
#else
    ScriptedThread thread;
    thread.onThread([](ThreadPort &port) {
        port.addObject({ "Item", "thrower",
                         []() -> Values { throw std::runtime_error("no reading today"); },
                         [](const std::string &, const Value &) -> bool {
                             throw std::runtime_error("no writing either");
                         } });
    });
    const QString read =
            resultText(call(QStringLiteral("object_inspect"),
                            { { QStringLiteral("object"), QStringLiteral("thrower") } }));
    EXPECT_TRUE(read.contains(QStringLiteral("no reading today"))) << read.toStdString();
    const QJsonObject set = call(QStringLiteral("object_set"),
                                 { { QStringLiteral("object"), QStringLiteral("thrower") },
                                   { QStringLiteral("property"), QStringLiteral("n") },
                                   { QStringLiteral("value"), 1 } });
    EXPECT_TRUE(set.value(QStringLiteral("isError")).toBool());
    EXPECT_TRUE(resultText(set).contains(QStringLiteral("no writing either")))
            << resultText(set).toStdString();
    // The thread went on: it still answers.
    thread.onThread([](ThreadPort &port) { port.addObject(item("after", 5)); });
    const QString after =
            resultText(call(QStringLiteral("object_inspect"),
                            { { QStringLiteral("object"), QStringLiteral("after") } }));
    EXPECT_TRUE(after.contains(QStringLiteral("n = 5"))) << after.toStdString();
#endif
}

TEST_F(ThreadPortTest, APortObjectAndItsMethodsSayWhatTheyAreFor)
{
    // Design 0181: a description on the object and on a method shows in object_inspect; a
    // method without one shows only its signature, and an overload has its own.
    ScriptedThread thread;
    thread.onThread([](ThreadPort &port) {
        PortObject world{ "World", "world", [] { return Values{ { "tick", 7 } }; } };
        world.description = "The simulation: tick is the ticks run so far.";
        PortMethod step{ "step", { "n" }, [](const Values &) { return Value(8); } };
        step.description = "Advances the world n ticks; returns the tick.";
        PortMethod stepOnce{ "step", { }, [](const Values &) { return Value(8); } };
        stepOnce.description = "Advances the world one tick.";
        world.methods = { step, stepOnce,
                          PortMethod{ "reset", { }, [](const Values &) { return Value(); } } };
        port.addObject(world);
        port.addObject({ "Plain", "plain", [] { return Values{ { "n", 1 } }; } });
    });
    const QString inspected =
            resultText(call(QStringLiteral("object_inspect"),
                            { { QStringLiteral("object"), QStringLiteral("world") } }));
    EXPECT_TRUE(inspected.contains(QStringLiteral(
            "description: The simulation: tick is the ticks run so far.\nmethods (object_invoke):\n"
            "  step(n): Advances the world n ticks; returns the tick.\n"
            "  step(): Advances the world one tick.\n  reset()")))
            << inspected.toStdString();
    const QJsonObject data =
            client->callToolWithMeta(QStringLiteral("object_inspect"),
                                     { { QStringLiteral("object"), QStringLiteral("world") } },
                                     { { QStringLiteral("sonde/structured"), true } });
    EXPECT_EQ(data.value(QStringLiteral("structuredContent"))
                      .toObject()
                      .value(QStringLiteral("description"))
                      .toString(),
              QStringLiteral("The simulation: tick is the ticks run so far."));

    // Without one, nothing is added.
    const QString plain =
            resultText(call(QStringLiteral("object_inspect"),
                            { { QStringLiteral("object"), QStringLiteral("plain") } }));
    EXPECT_FALSE(plain.contains(QStringLiteral("description"))) << plain.toStdString();
    const QJsonObject plainData =
            client->callToolWithMeta(QStringLiteral("object_inspect"),
                                     { { QStringLiteral("object"), QStringLiteral("plain") } },
                                     { { QStringLiteral("sonde/structured"), true } });
    EXPECT_FALSE(plainData.value(QStringLiteral("structuredContent"))
                         .toObject()
                         .contains(QStringLiteral("description")));
    // An error lists the signatures alone.
    const QString none = resultText(call(QStringLiteral("object_invoke"),
                                         { { QStringLiteral("object"), QStringLiteral("world") },
                                           { QStringLiteral("method"), QStringLiteral("jump") } }));
    EXPECT_TRUE(none.contains(QStringLiteral("its methods are step(n), step(), reset()")))
            << none.toStdString();
}

TEST_F(ThreadPortTest, APortObjectsMethodsAreCalledOnItsThread)
{
    ScriptedThread thread;
    const auto limit = std::make_shared<std::int64_t>(0);
    const auto calledOn = std::make_shared<std::thread::id>();
    thread.onThread([limit, calledOn](ThreadPort &port) {
        port.addObject({ "Connection",
                         "peer",
                         [limit] { return Values{ { "limit", *limit } }; },
                         { },
                         { },
                         { { "setLimit",
                             { "kbps" },
                             [limit, calledOn](const Values &a) {
                                 *calledOn = std::this_thread::get_id();
                                 *limit = std::get<std::int64_t>(a.at("kbps").variant());
                                 return Value(*limit * 2);
                             } },
                           { "fail", { }, [](const Values &) -> Value {
#if SONDE_TEST_EXCEPTIONS
                                throw std::runtime_error("cannot");
#else
                                return Value("cannot");
#endif
                            } } } });
    });
    const auto invoke = [this](const QString &method, const QJsonArray &args) {
        return call(QStringLiteral("object_invoke"),
                    { { QStringLiteral("object"), QStringLiteral("peer") },
                      { QStringLiteral("method"), method },
                      { QStringLiteral("args"), args } });
    };
    const QJsonObject set = invoke(QStringLiteral("setLimit"), { 64 });
    EXPECT_EQ(resultText(set), QStringLiteral("Invoked setLimit -> 128"));
    EXPECT_EQ(set.value(QStringLiteral("structuredContent"))
                      .toObject()
                      .value(QStringLiteral("value")),
              QJsonValue(128)); // design 0180
    EXPECT_EQ(*limit, 64);
    EXPECT_NE(*calledOn, std::this_thread::get_id());
    // Its values were read again after the call.
    const QString inspected =
            resultText(call(QStringLiteral("object_inspect"),
                            { { QStringLiteral("object"), QStringLiteral("peer") } }));
    EXPECT_TRUE(inspected.contains(QStringLiteral("limit = 64"))) << inspected.toStdString();
    // One a line (design 0164).
    EXPECT_TRUE(inspected.contains(
            QStringLiteral("methods (object_invoke):\n  setLimit(kbps)\n  fail()")))
            << inspected.toStdString();

#if SONDE_TEST_EXCEPTIONS
    const QJsonObject threw = invoke(QStringLiteral("fail"), { });
    EXPECT_TRUE(threw.value(QStringLiteral("isError")).toBool());
    EXPECT_EQ(resultText(threw), QStringLiteral("fail threw: cannot"));
#endif
    const QJsonObject none = invoke(QStringLiteral("nothing"), { });
    EXPECT_TRUE(resultText(none).contains(QStringLiteral("its methods are setLimit(kbps), fail()")))
            << resultText(none).toStdString();
    const QJsonObject count = invoke(QStringLiteral("setLimit"), { });
    EXPECT_TRUE(resultText(count).startsWith(QStringLiteral("'setLimit' takes other arguments")))
            << resultText(count).toStdString();

    // By name (design 0164): exactly its arguments' names.
    const auto byName = [this](const QString &method, const QJsonObject &args) {
        return call(QStringLiteral("object_invoke"),
                    { { QStringLiteral("object"), QStringLiteral("peer") },
                      { QStringLiteral("method"), method },
                      { QStringLiteral("args"), args } });
    };
    EXPECT_EQ(resultText(byName(QStringLiteral("setLimit"), { { QStringLiteral("kbps"), 8 } })),
              QStringLiteral("Invoked setLimit -> 16"));
    EXPECT_EQ(*limit, 8);
    const QJsonObject wrong = byName(QStringLiteral("setLimit"), { { QStringLiteral("kpbs"), 8 } });
    EXPECT_TRUE(wrong.value(QStringLiteral("isError")).toBool());
    EXPECT_EQ(resultText(wrong),
              QStringLiteral("setLimit takes kbps: 'kbps' is missing, 'kpbs' isn't one"));
    EXPECT_EQ(resultText(byName(QStringLiteral("fail"), { { QStringLiteral("x"), 1 } })),
              QStringLiteral("fail takes no arguments: 'x' isn't one"));
    EXPECT_EQ(*limit, 8);
}

namespace {
/// @brief The warnings caught, from any thread.
struct CaughtWarnings
{
    std::mutex mutex; ///< Guards messages.
    QStringList messages; ///< The warnings, in the order they came.
};

/// @brief The warnings catchWarnings() caught.
CaughtWarnings &caughtWarnings()
{
    static CaughtWarnings caught;
    return caught;
}

/// @brief A message handler that keeps the warnings in caughtWarnings(), from any thread.
void catchWarnings(QtMsgType type, const QMessageLogContext & /*context*/, const QString &message)
{
    if (type == QtWarningMsg) {
        const std::scoped_lock lock(caughtWarnings().mutex);
        caughtWarnings().messages << message;
    }
}
} // namespace

TEST_F(ThreadPortTest, APortMethodsOfOneNameAreOverloads)
{
    // Mote's world_debug.clear, with and without a size (design 0177).
    ScriptedThread thread;
    const auto calledWith = std::make_shared<std::string>();
    {
        const std::scoped_lock lock(caughtWarnings().mutex);
        caughtWarnings().messages.clear();
    }
    const QtMessageHandler original = qInstallMessageHandler(catchWarnings);
    thread.onThread([calledWith](ThreadPort &port) {
        const auto record = [calledWith](const std::string &what) {
            return [calledWith, what](const Values &) {
                *calledWith = what;
                return Value();
            };
        };
        port.addObject({ "WorldDebug",
                         "world_debug",
                         [] { return Values{ }; },
                         { },
                         { },
                         { { "clear", { }, record("clear()") },
                           { "clear", { "chunks_x", "chunks_y" }, record("clear(x, y)") },
                           { "move", { "x", "y" }, record("move(x, y)") },
                           { "move", { "dx", "dy" }, record("move(dx, dy)") },
                           { "same", { "a" }, record("same first") },
                           { "same", { "a" }, record("same second") } } });
    });
    qInstallMessageHandler(original);
    {
        // Only the two that can't be told apart, when the object is added.
        const std::scoped_lock lock(caughtWarnings().mutex);
        const QStringList &warnings = caughtWarnings().messages;
        ASSERT_EQ(warnings.size(), 1) << warnings.join(u'\n').toStdString();
        EXPECT_EQ(warnings.at(0),
                  QStringLiteral("Sonde: port object 'world_debug' has two methods same(a): "
                                 "object_invoke refuses them"));
    }
    const auto invoke = [this](const QString &method, const QJsonValue &args) {
        return call(QStringLiteral("object_invoke"),
                    { { QStringLiteral("object"), QStringLiteral("world_debug") },
                      { QStringLiteral("method"), method },
                      { QStringLiteral("args"), args } });
    };

    // Each overload is reached: by name, in order, and with nothing given.
    EXPECT_EQ(resultText(invoke(QStringLiteral("clear"), QJsonArray())),
              QStringLiteral("Invoked clear"));
    EXPECT_EQ(*calledWith, "clear()");
    EXPECT_EQ(resultText(invoke(QStringLiteral("clear"),
                                QJsonObject{ { QStringLiteral("chunks_y"), 2 },
                                             { QStringLiteral("chunks_x"), 3 } })),
              QStringLiteral("Invoked clear"));
    EXPECT_EQ(*calledWith, "clear(x, y)");
    calledWith->clear();
    EXPECT_EQ(resultText(invoke(QStringLiteral("clear"), QJsonObject())),
              QStringLiteral("Invoked clear"));
    EXPECT_EQ(*calledWith, "clear()");
    EXPECT_EQ(resultText(invoke(QStringLiteral("clear"), QJsonArray{ 3, 2 })),
              QStringLiteral("Invoked clear"));
    EXPECT_EQ(*calledWith, "clear(x, y)");

    // None fits: each overload is named.
    calledWith->clear();
    const QJsonObject oneName =
            invoke(QStringLiteral("clear"), QJsonObject{ { QStringLiteral("chunks_x"), 3 } });
    EXPECT_TRUE(oneName.value(QStringLiteral("isError")).toBool());
    EXPECT_EQ(resultText(oneName),
              QStringLiteral("No overload of 'clear' takes chunks_x. Candidates: clear(), "
                             "clear(chunks_x, chunks_y)"));
    EXPECT_EQ(resultText(invoke(QStringLiteral("clear"), QJsonArray{ 3 })),
              QStringLiteral("No overload of 'clear' takes 1 argument(s). Candidates: clear(), "
                             "clear(chunks_x, chunks_y)"));
    EXPECT_TRUE(calledWith->empty());

    // Same count, other names: by name only.
    const QJsonObject inOrder = invoke(QStringLiteral("move"), QJsonArray{ 1, 2 });
    EXPECT_TRUE(inOrder.value(QStringLiteral("isError")).toBool());
    EXPECT_EQ(resultText(inOrder),
              QStringLiteral("'move' is ambiguous: move(x, y) and move(dx, dy) take 2 "
                             "argument(s); give them by name"));
    EXPECT_TRUE(calledWith->empty());
    EXPECT_EQ(resultText(invoke(
                      QStringLiteral("move"),
                      QJsonObject{ { QStringLiteral("dx"), 1 }, { QStringLiteral("dy"), 2 } })),
              QStringLiteral("Invoked move"));
    EXPECT_EQ(*calledWith, "move(dx, dy)");

    // The same names: refused either way.
    calledWith->clear();
    EXPECT_EQ(resultText(invoke(QStringLiteral("same"), QJsonObject{ { QStringLiteral("a"), 1 } })),
              QStringLiteral("'same' is ambiguous: two methods are same(a)"));
    EXPECT_EQ(resultText(invoke(QStringLiteral("same"), QJsonArray{ 1 })),
              QStringLiteral("'same' is ambiguous: two methods are same(a)"));
    EXPECT_TRUE(calledWith->empty());
}

TEST_F(ThreadPortTest, ATimedPortMethodSaysHowLongItRanWithoutTheWaitForThePump)
{
    // Measured around the method on the port's thread (design 0178): its 20 ms, but not the
    // 200 ms the thread waits before it pumps; compared with this machine's clock.
    ScriptedThread thread;
    thread.onThread([](ThreadPort &port) {
        port.addObject({ "Lua",
                         "lua",
                         [] { return Values{ }; },
                         { },
                         { },
                         { { "work", { }, [](const Values &) {
                                std::this_thread::sleep_for(std::chrono::milliseconds(20));
                                return Value("done");
                            } } } });
    });
    constexpr auto kHeld = std::chrono::milliseconds(200);
    thread.holdPumps(true);
    std::thread release([&thread, kHeld] {
        std::this_thread::sleep_for(kHeld);
        thread.holdPumps(false);
    });
    QElapsedTimer whole;
    whole.start();
    const QJsonObject timed = call(QStringLiteral("object_invoke"),
                                   { { QStringLiteral("object"), QStringLiteral("lua") },
                                     { QStringLiteral("method"), QStringLiteral("work") },
                                     { QStringLiteral("timed"), true } });
    const double wholeMs = static_cast<double>(whole.nsecsElapsed()) / 1e6;
    release.join();
    const double ms = timed.value(QStringLiteral("structuredContent"))
                              .toObject()
                              .value(QStringLiteral("durationMs"))
                              .toDouble(-1);
    EXPECT_GE(wholeMs, static_cast<double>(kHeld.count())) << resultText(timed).toStdString();
    EXPECT_GE(ms, 20.0) << resultText(timed).toStdString();
    EXPECT_LE(ms, wholeMs - static_cast<double>(kHeld.count())) << resultText(timed).toStdString();
    EXPECT_EQ(timed.value(QStringLiteral("structuredContent"))
                      .toObject()
                      .value(QStringLiteral("$message"))
                      .toString(),
              QStringLiteral("Invoked work -> \"done\" in %1 ms").arg(ms, 0, 'f', 1));
}

TEST_F(ThreadPortTest, APortMethodCanReturnValues)
{
    // A result and a reason, which one Value can't hold (design 0160).
    ScriptedThread thread;
    const auto calls = std::make_shared<int>(0);
    thread.onThread([calls](ThreadPort &port) {
        PortMethod reload{ "reload", { "file" } };
        reload.callForValues = [](const Values &a) {
            return Values{ { "ok", false },
                           { "error",
                             std::get<std::string>(a.at("file").variant())
                                     + ":45: '=' expected near 'is'" } };
        };
        PortMethod both{ "both", { } };
        both.call = [calls](const Values &) {
            ++*calls;
            return Value("call");
        };
        both.callForValues = [](const Values &) { return Values{ { "from", "callForValues" } }; };
        PortMethod fail{ "fail", { } };
        fail.callForValues = [](const Values &) -> Values {
#if SONDE_TEST_EXCEPTIONS
            throw std::runtime_error("cannot");
#else
            return { };
#endif
        };
        port.addObject({ "LuaState",
                         "lua",
                         [] { return Values{ }; },
                         { },
                         { },
                         { std::move(reload), std::move(both), std::move(fail) } });
    });
    const auto invoke = [this](const QString &method, const QJsonArray &args) {
        return call(QStringLiteral("object_invoke"),
                    { { QStringLiteral("object"), QStringLiteral("lua") },
                      { QStringLiteral("method"), method },
                      { QStringLiteral("args"), args } });
    };
    const QJsonObject reloaded = invoke(QStringLiteral("reload"), { QStringLiteral("main.lua") });
    EXPECT_FALSE(reloaded.value(QStringLiteral("isError")).toBool());
    EXPECT_EQ(resultText(reloaded),
              QStringLiteral("Invoked reload -> {\"error\":\"main.lua:45: '=' expected near "
                             "'is'\",\"ok\":false}"));
    // The record as data too, for a script (design 0180).
    const QJsonObject record = reloaded.value(QStringLiteral("structuredContent"))
                                       .toObject()
                                       .value(QStringLiteral("value"))
                                       .toObject();
    EXPECT_EQ(record.value(QStringLiteral("ok")), QJsonValue(false));
    EXPECT_EQ(record.value(QStringLiteral("error")),
              QJsonValue(QStringLiteral("main.lua:45: '=' expected near 'is'")));
    EXPECT_EQ(resultText(invoke(QStringLiteral("both"), { })),
              QStringLiteral("Invoked both -> {\"from\":\"callForValues\"}"));
    EXPECT_EQ(*calls, 0);
#if SONDE_TEST_EXCEPTIONS
    const QJsonObject threw = invoke(QStringLiteral("fail"), { });
    EXPECT_TRUE(threw.value(QStringLiteral("isError")).toBool());
    EXPECT_EQ(resultText(threw), QStringLiteral("fail threw: cannot"));
#endif
}

TEST(ThreadPorts, AValueHoldsAListOrARecordBesideItsVariant)
{
    // Design 0192: beside the variant, which holds nothing for them, so that a visit of
    // every alternative, as an application may write, still builds and still covers it.
    const Value list(std::vector<Value>{ 1, "two", 3.5 });
    const Value record(Values{ { "r", 0.2 }, { "g", 0.4 } });
    ASSERT_TRUE(list.isList());
    EXPECT_FALSE(list.isRecord());
    EXPECT_EQ(list.list()->size(), 3U);
    EXPECT_EQ(std::get<std::string>(list.list()->at(1).variant()), "two");
    ASSERT_TRUE(record.isRecord());
    EXPECT_EQ(record.list(), nullptr);
    EXPECT_EQ(std::get<double>(record.record()->at("g").variant()), 0.4);
    const auto kind = [](const Value &v) {
        return std::visit(
                [](const auto &held) -> std::string {
                    using T = std::decay_t<decltype(held)>;
                    if constexpr (std::is_same_v<T, std::monostate>) {
                        return "nothing";
                    } else if constexpr (std::is_same_v<T, bool>) {
                        return "bool";
                    } else if constexpr (std::is_same_v<T, std::int64_t>) {
                        return "integer";
                    } else if constexpr (std::is_same_v<T, double>) {
                        return "double";
                    } else {
                        return "string";
                    }
                },
                v.variant());
    };
    EXPECT_EQ(kind(list), "nothing");
    EXPECT_EQ(kind(record), "nothing");
    EXPECT_EQ(kind(Value(7)), "integer");
    EXPECT_FALSE(Value().isList());
    // A copy shares what it holds.
    const Value copy = list; // NOLINT(performance-unnecessary-copy-initialization)
    EXPECT_EQ(copy.list(), list.list());
}

TEST_F(ThreadPortTest, APortObjectShowsAndTakesListsAndRecords)
{
    // Design 0192: a colour as one record, set in one write; a list of pads. A value that
    // wasn't a list or a record isn't given one.
    ScriptedThread thread;
    const auto state = std::make_shared<Values>(
            Values{ { "ambient", Values{ { "r", 0.2 }, { "g", 0.2 }, { "b", 0.3 } } },
                    { "pads", std::vector<Value>{ "pad 1", "pad 2" } },
                    { "level", 3 } });
    const auto writes = std::make_shared<int>(0);
    thread.onThread([state, writes](ThreadPort &port) {
        PortObject lighting{ "Lighting", "lighting", [state] { return *state; } };
        lighting.write = [state, writes](const std::string &valueName, const Value &value) {
            ++*writes;
            (*state)[valueName] = value;
            return true;
        };
        port.addObject(std::move(lighting));
    });
    const QJsonObject inspected =
            client->callToolWithMeta(QStringLiteral("object_inspect"),
                                     { { QStringLiteral("object"), QStringLiteral("lighting") } },
                                     { { QStringLiteral("sonde/structured"), true } });
    QJsonObject shown;
    for (const auto &p : inspected.value(QStringLiteral("structuredContent"))
                                 .toObject()
                                 .value(QStringLiteral("properties"))
                                 .toArray()) {
        shown.insert(p.toObject().value(QStringLiteral("name")).toString(),
                     p.toObject().value(QStringLiteral("value")));
    }
    EXPECT_EQ(shown.value(QStringLiteral("ambient")).toObject().value(QStringLiteral("b")), 0.3)
            << resultText(inspected).toStdString();
    EXPECT_EQ(shown.value(QStringLiteral("pads")).toArray(),
              QJsonArray({ QStringLiteral("pad 1"), QStringLiteral("pad 2") }));

    const auto set = [this](const QString &property, const QJsonValue &value) {
        return call(QStringLiteral("object_set"),
                    { { QStringLiteral("object"), QStringLiteral("lighting") },
                      { QStringLiteral("property"), property },
                      { QStringLiteral("value"), value } });
    };
    const QJsonObject warm = set(QStringLiteral("ambient"),
                                 QJsonObject{ { QStringLiteral("r"), 0.5 },
                                              { QStringLiteral("g"), 0.3 },
                                              { QStringLiteral("b"), 0.1 } });
    EXPECT_FALSE(warm.value(QStringLiteral("isError")).toBool()) << resultText(warm).toStdString();
    EXPECT_EQ(*writes, 1);
    Value ambient;
    thread.onThread([&ambient, state](ThreadPort &) { ambient = state->at("ambient"); });
    ASSERT_TRUE(ambient.isRecord());
    EXPECT_EQ(std::get<double>(ambient.record()->at("r").variant()), 0.5);
    const QJsonObject pads = set(QStringLiteral("pads"), QJsonArray{ QStringLiteral("pad 3") });
    EXPECT_FALSE(pads.value(QStringLiteral("isError")).toBool()) << resultText(pads).toStdString();
    EXPECT_EQ(*writes, 2);

    // level was a number: a record isn't passed, and write() isn't called.
    const QJsonObject refused =
            set(QStringLiteral("level"), QJsonObject{ { QStringLiteral("a"), 1 } });
    EXPECT_TRUE(refused.value(QStringLiteral("isError")).toBool());
    EXPECT_EQ(resultText(refused),
              QStringLiteral("level takes a bool, a number, a string or null"));
    EXPECT_EQ(*writes, 2);
}

TEST_F(ThreadPortTest, APortMethodsArgumentsHaveKindsCheckedBeforeTheCall)
{
    // Design 0192: shown in the signature, with what each is; a call that doesn't fit is
    // refused, naming the argument, without calling the method.
    ScriptedThread thread;
    const auto given = std::make_shared<Values>();
    const auto calls = std::make_shared<int>(0);
    thread.onThread([given, calls](ThreadPort &port) {
        PortMethod spawn{ "spawn_circle", { "x", "radius", "material" } };
        spawn.kinds = { { "x", PortKind::number() },
                        { "radius", PortKind::whole("in cells") },
                        { "material", PortKind::oneOf({ "sand", "water" }) } };
        spawn.call = [given, calls](const Values &a) {
            ++*calls;
            *given = a;
            return Value();
        };
        PortMethod tag{ "tag", { "names", "note" } };
        tag.kinds = { { "names", PortKind::list() } };
        tag.call = [calls](const Values &a) {
            ++*calls;
            return Value(static_cast<long long>(a.at("names").list()->size()));
        };
        PortMethod at{ "material_at", { "x" }, [](const Values &) { return Value("sand"); } };
        at.readOnly = true;
        port.addObject({ "World",
                         "world",
                         [] { return Values{ }; },
                         { },
                         { },
                         { std::move(spawn), std::move(tag), std::move(at) } });
    });
    const QString inspected =
            resultText(call(QStringLiteral("object_inspect"),
                            { { QStringLiteral("object"), QStringLiteral("world") } }));
    EXPECT_TRUE(inspected.contains(QStringLiteral(
            "  spawn_circle(x: number, radius: whole, material: \"sand\" | \"water\") "
            "(radius: in cells)\n  tag(names: list, note)\n  material_at(x) (reads only)")))
            << inspected.toStdString();

    const auto invoke = [this](const QString &method, const QJsonObject &args) {
        return call(QStringLiteral("object_invoke"),
                    { { QStringLiteral("object"), QStringLiteral("world") },
                      { QStringLiteral("method"), method },
                      { QStringLiteral("args"), args } });
    };
    const auto spawnWith = [&](const QJsonValue &radius, const QString &material) {
        return invoke(QStringLiteral("spawn_circle"),
                      { { QStringLiteral("x"), 4 },
                        { QStringLiteral("radius"), radius },
                        { QStringLiteral("material"), material } });
    };
    const QJsonObject fraction = spawnWith(2.5, QStringLiteral("sand"));
    EXPECT_TRUE(fraction.value(QStringLiteral("isError")).toBool());
    EXPECT_EQ(resultText(fraction), QStringLiteral("spawn_circle's 'radius' takes a whole number"));
    EXPECT_EQ(resultText(spawnWith(3, QStringLiteral("lava"))),
              QStringLiteral("spawn_circle's 'material' takes one of \"sand\" | \"water\""));
    EXPECT_EQ(*calls, 0);

    // A whole number given as 3.0 is 3; a number given as a whole number is a double.
    const QJsonObject spawned = spawnWith(3.0, QStringLiteral("water"));
    EXPECT_FALSE(spawned.value(QStringLiteral("isError")).toBool())
            << resultText(spawned).toStdString();
    EXPECT_EQ(*calls, 1);
    Values got;
    thread.onThread([&got, given](ThreadPort &) { got = *given; });
    EXPECT_EQ(std::get<std::int64_t>(got.at("radius").variant()), 3);
    EXPECT_EQ(std::get<double>(got.at("x").variant()), 4.0);

    // Only an argument of kind list takes a list.
    EXPECT_EQ(resultText(invoke(QStringLiteral("tag"),
                                { { QStringLiteral("names"), QJsonArray{ 1, 2 } },
                                  { QStringLiteral("note"), QJsonArray{ 1 } } })),
              QStringLiteral("tag's 'note' takes a bool, a number, a string or null"));
    EXPECT_EQ(resultText(invoke(QStringLiteral("tag"),
                                { { QStringLiteral("names"), QJsonArray{ 1, 2 } },
                                  { QStringLiteral("note"), QStringLiteral("x") } })),
              QStringLiteral("Invoked tag -> 2"));
}

TEST_F(ThreadPortTest, APortMethodCanAnswerWithRows)
{
    // Design 0192: the files of the folder it is given, as model_read shows a table, with no
    // state on the object.
    ScriptedThread thread;
    thread.onThread([](ThreadPort &port) {
        PortMethod list{ "list", { "folder" } };
        list.readOnly = true;
        list.callForRows = [](const Values &a) {
            const std::string folder = std::get<std::string>(a.at("folder").variant());
            PortRows rows{ 0, { "File", "Size" }, { } };
            for (int i = 0; i < 60; ++i) {
                rows.rows.push_back(
                        { { folder + "/save" + std::to_string(i), std::to_string(i * 10) },
                          false,
                          false,
                          { { "id", i } } });
            }
            return rows;
        };
        port.addObject(
                { "Saves", "saves", [] { return Values{ }; }, { }, { }, { std::move(list) } });
    });
    const QJsonObject listed =
            call(QStringLiteral("object_invoke"),
                 { { QStringLiteral("object"), QStringLiteral("saves") },
                   { QStringLiteral("method"), QStringLiteral("list") },
                   { QStringLiteral("args"), QJsonArray{ QStringLiteral("slots") } } });
    EXPECT_FALSE(listed.value(QStringLiteral("isError")).toBool())
            << resultText(listed).toStdString();
    EXPECT_TRUE(resultText(listed).startsWith(
            QStringLiteral("Invoked list: 60 row(s) x 2 column(s). The first 50 are here")))
            << resultText(listed).toStdString();
    const QJsonObject data = listed.value(QStringLiteral("structuredContent")).toObject();
    const QJsonArray rows = data.value(QStringLiteral("rows")).toArray();
    ASSERT_EQ(rows.size(), 50);
    EXPECT_EQ(data.value(QStringLiteral("rowCount")), 60);
    EXPECT_TRUE(data.value(QStringLiteral("more")).toBool());
    EXPECT_EQ(data.value(QStringLiteral("headers")).toArray(),
              QJsonArray({ QStringLiteral("File"), QStringLiteral("Size") }));
    EXPECT_EQ(rows.at(1).toObject().value(QStringLiteral("id")), 1);
}

TEST_F(ThreadPortTest, APortObjectsRowsAreReadOnItsThreadByModelRead)
{
    EXPECT_FALSE(server.hasTool(QStringLiteral("model_read"))); // no rows yet
    ScriptedThread thread;
    const auto readOn = std::make_shared<std::thread::id>();
    const auto fail = std::make_shared<bool>(false);
    thread.onThread([readOn, fail](ThreadPort &port) {
        PortObject endpoints{ "EndpointTable", "endpoints", [] { return Values{ }; } };
        endpoints.rows = [readOn, fail](int first, int count) -> std::optional<PortRows> {
            *readOn = std::this_thread::get_id();
#if SONDE_TEST_EXCEPTIONS
            if (*fail)
                throw std::runtime_error("database closed");
#endif
            PortRows rows{ 1200, { "Endpoint", "Calls" }, { } };
            for (int r = first; r < std::min(first + count, rows.total); ++r) {
                rows.rows.push_back({ { "/api/" + std::to_string(r), std::to_string(r * 3) },
                                      r == 2,
                                      false,
                                      { { "id", r } } });
            }
            if (first == 5 && !rows.rows.empty())
                rows.rows.front().cells.emplace_back("a cell too many");
            return rows;
        };
        port.addObject(std::move(endpoints));
        port.addObject({ "Plain", "plain", [] { return Values{ }; } });
    });
    // Added on the server's thread, as the port object with rows comes.
    ASSERT_TRUE(waitUntil([this] { return server.hasTool(QStringLiteral("model_read")); }));
    const auto read = [this](QJsonObject args) {
        args.insert(QStringLiteral("object"), QStringLiteral("endpoints"));
        return call(QStringLiteral("model_read"), args);
    };

    // None, for the count (tour run 17), as a model's.
    const QJsonObject noRows = read({ { QStringLiteral("rows"), 0 } })
                                       .value(QStringLiteral("structuredContent"))
                                       .toObject();
    EXPECT_TRUE(noRows.value(QStringLiteral("rows")).toArray().isEmpty());
    EXPECT_EQ(noRows.value(QStringLiteral("rowCount")).toInt(), 1200);

    const QJsonObject first = read({ { QStringLiteral("rows"), 3 } });
    EXPECT_NE(*readOn, std::this_thread::get_id());
    const QJsonObject result = first.value(QStringLiteral("structuredContent")).toObject();
    EXPECT_EQ(result.value(QStringLiteral("source")).toString(), QStringLiteral("port"));
    EXPECT_EQ(result.value(QStringLiteral("rowCount")).toInt(), 1200);
    EXPECT_EQ(result.value(QStringLiteral("headers")).toArray(),
              (QJsonArray{ QStringLiteral("Endpoint"), QStringLiteral("Calls") }));
    EXPECT_TRUE(result.value(QStringLiteral("more")).toBool());
    const QJsonArray rows = result.value(QStringLiteral("rows")).toArray();
    ASSERT_EQ(rows.size(), 3) << resultText(first).toStdString();
    const QJsonObject third = rows.at(2).toObject();
    EXPECT_EQ(third.value(QStringLiteral("cells"))
                      .toArray()
                      .at(0)
                      .toObject()
                      .value(QStringLiteral("display")),
              QStringLiteral("/api/2"));
    EXPECT_TRUE(third.value(QStringLiteral("selected")).toBool());
    EXPECT_EQ(third.value(QStringLiteral("id")).toInt(), 2);
    EXPECT_TRUE(resultText(first).contains(QStringLiteral("read on its thread, from its port")))
            << resultText(first).toStdString();
    EXPECT_FALSE(resultText(first).contains(QStringLiteral("for 2 headers")))
            << resultText(first).toStdString();

    // Compact: each cell its text, the row's other fields kept (design 0161).
    const QJsonObject compact =
            read({ { QStringLiteral("rows"), 3 }, { QStringLiteral("compact"), true } })
                    .value(QStringLiteral("structuredContent"))
                    .toObject();
    const QJsonObject third2 = compact.value(QStringLiteral("rows")).toArray().at(2).toObject();
    EXPECT_EQ(third2.value(QStringLiteral("cells")).toArray(),
              (QJsonArray{ QStringLiteral("/api/2"), QStringLiteral("6") }));
    EXPECT_TRUE(third2.value(QStringLiteral("selected")).toBool());
    EXPECT_EQ(third2.value(QStringLiteral("id")).toInt(), 2);

    // A row with a cell more than the headers is a mistake in the rows function: said.
    const QJsonObject wide = read({ { QStringLiteral("row"), 5 }, { QStringLiteral("rows"), 2 } });
    EXPECT_TRUE(resultText(wide).contains(
            QStringLiteral("1 of the 2 rows read has 3 cell(s) for 2 headers.")))
            << resultText(wide).toStdString();

    // 'find' pages through the table on the thread; 'columns' by header.
    const QJsonObject found =
            read({ { QStringLiteral("find"), QStringLiteral("/api/1150") },
                   { QStringLiteral("columns"), QJsonArray{ QStringLiteral("calls") } } });
    const QJsonArray match = found.value(QStringLiteral("structuredContent"))
                                     .toObject()
                                     .value(QStringLiteral("rows"))
                                     .toArray();
    ASSERT_EQ(match.size(), 1) << resultText(found).toStdString();
    EXPECT_EQ(match.at(0).toObject().value(QStringLiteral("row")).toInt(), 1150);
    EXPECT_EQ(match.at(0).toObject().value(QStringLiteral("cells")).toArray(),
              (QJsonArray{ QJsonObject{ { QStringLiteral("display"), QStringLiteral("3450") } } }));

    const QJsonObject none = call(QStringLiteral("model_read"),
                                  { { QStringLiteral("object"), QStringLiteral("plain") } });
    EXPECT_TRUE(resultText(none).endsWith(
            QStringLiteral("Plain#plain has no rows: give its PortObject a rows function")))
            << resultText(none).toStdString();

    // Here model_read is Core's: it reads port objects only, and says so of anything else.
    const QJsonObject app = call(QStringLiteral("model_read"),
                                 { { QStringLiteral("object"), QStringLiteral("scripted") } });
    EXPECT_TRUE(resultText(app).contains(QStringLiteral("isn't a port object")))
            << resultText(app).toStdString();

#if SONDE_TEST_EXCEPTIONS
    *fail = true; // read on the thread only when it pumps: after this
    const QJsonObject threw = read({ });
    EXPECT_TRUE(threw.value(QStringLiteral("isError")).toBool());
    EXPECT_EQ(resultText(threw), QStringLiteral("Its rows function threw: database closed"));
#endif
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
                .contains(QStringLiteral("running = true"));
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
    EXPECT_TRUE(inspected.contains(QStringLiteral("count = 0"))) << inspected.toStdString();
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
