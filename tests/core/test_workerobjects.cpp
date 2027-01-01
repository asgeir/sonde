// Objects on worker threads (design 0059): shown with their thread, read, written and called
// on their own thread, their signals watched, and a clear failure where the thread runs no
// event loop. Also bare object names with dots.

#include <sonde/introspectiontools.h>
#include <sonde/objecttree.h>
#include <sonde/server.h>

#include "objectnames_p.h"
#include "testobject.h"
#include "testsupport.h"
#include "workerobject.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QDeadlineTimer>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QPointer>
#include <QtCore/QProperty>
#include <QtCore/QThread>
#include <QtCore/QTimer>

#include <gtest/gtest.h>

#include <array>
#include <atomic>
#include <cstddef>
#include <functional>
#include <memory>
#include <new>

using namespace Sonde;
using namespace SondeTest;

namespace {

/// @brief The roots provider key the tests use.
QString provider()
{
    return QStringLiteral("test-worker-objects");
}

/// @brief A thread whose run() loops without an event loop, as a decoder's might.
class NoLoopThread : public QThread
{
public:
    /// @brief Ends run().
    void finish() { m_stop = true; }

protected:
    /// @brief Waits for finish(), running no event loop.
    void run() override
    {
        while (!m_stop)
            QThread::msleep(5);
    }

private:
    std::atomic<bool> m_stop = false; ///< Set by finish().
};

/// @brief A server with the introspection tools, a client, and a WorkerObject "counter" on a
///        thread "counter-thread" with an event loop, exposed by a roots provider.
class WorkerObjectsTest : public ::testing::Test
{
protected:
    /// @brief Starts the thread, moves the object, registers the provider, connects.
    void SetUp() override
    {
        thread.setObjectName(QStringLiteral("counter-thread"));
        thread.start();
        counter.moveToThread(&thread);
        const QPointer<QObject> exposed(&counter);
        ObjectTree::addRootsProvider(provider(), [exposed] {
            return exposed ? QObjectList{ exposed.data() } : QObjectList{ };
        });
        name = uniqueName(QStringLiteral("workers"));
        installIntrospectionTools(server);
        ASSERT_TRUE(server.listenLocal(name));
        client = std::make_unique<LocalClient>(name);
        client->initialize();
    }

    /// @brief Unregisters the provider and stops the thread, leaving the object to this one.
    void TearDown() override
    {
        ObjectTree::addRootsProvider(provider(), [] { return QObjectList{ }; });
        thread.quit();
        thread.wait();
    }

    /// @brief Calls @p tool and returns its text.
    QString text(const QString &tool, const QJsonObject &args)
    {
        return client->callToolText(tool, args);
    }

    QThread thread; ///< Runs an event loop.
    WorkerObject counter{ QStringLiteral("counter") }; ///< Lives on thread.
    Server server; ///< Under test, in either threading mode.
    QString name; ///< Its socket name.
    std::unique_ptr<LocalClient> client; ///< Connected and initialized.
};

} // namespace

TEST_F(WorkerObjectsTest, TheTreeShowsAWorkerObjectWithItsThreadAndStopsThere)
{
    const QString tree = text(QStringLiteral("object_tree"), { });
    EXPECT_TRUE(tree.contains(QStringLiteral("SondeTest::WorkerObject#counter  (thread "
                                             "counter-thread; its children aren't listed)")))
            << tree.toStdString();
}

TEST_F(WorkerObjectsTest, InspectReadsTheObjectOnItsThread)
{
    const QString t = text(QStringLiteral("object_inspect"),
                           { { QStringLiteral("object"), QStringLiteral("counter") } });
    EXPECT_TRUE(t.contains(QStringLiteral("thread: counter-thread"))) << t.toStdString();
    EXPECT_TRUE(t.contains(QStringLiteral("count: int = 0"))) << t.toStdString();
    EXPECT_EQ(counter.lastThread.load(), &thread);
}

// Design 0194: an object of another thread has its event filters read on its thread.
TEST_F(WorkerObjectsTest, InspectListsAWorkerObjectsEventFilters)
{
    QObject filter;
    filter.setObjectName(QStringLiteral("workerFilter"));
    filter.moveToThread(&thread);
    QMetaObject::invokeMethod(
            &counter, [&] { counter.installEventFilter(&filter); }, Qt::BlockingQueuedConnection);
    const QString t = text(QStringLiteral("object_inspect"),
                           { { QStringLiteral("object"), QStringLiteral("counter") } });
    QThread *const here = QThread::currentThread();
    QMetaObject::invokeMethod(
            &counter,
            [&] {
                counter.removeEventFilter(&filter);
                filter.moveToThread(here);
            },
            Qt::BlockingQueuedConnection);
    EXPECT_TRUE(t.contains(QStringLiteral("\nevent filters (run first to last): ")))
            << t.toStdString();
    EXPECT_TRUE(t.contains(QStringLiteral("QObject#workerFilter"))) << t.toStdString();
}

TEST_F(WorkerObjectsTest, InspectingSomePropertiesNamesTheThreadToo)
{
    const QString t =
            text(QStringLiteral("object_inspect"),
                 { { QStringLiteral("object"), QStringLiteral("counter") },
                   { QStringLiteral("properties"), QJsonArray{ QStringLiteral("count") } } });
    EXPECT_TRUE(t.contains(QStringLiteral("#counter\nthread: counter-thread\n  count: int = 0")))
            << t.toStdString();
    EXPECT_EQ(counter.lastThread.load(), &thread);
}

TEST_F(WorkerObjectsTest, AStructuredInspectReadsTheObjectOnItsThread)
{
    const QJsonObject r =
            client->callToolWithMeta(QStringLiteral("object_inspect"),
                                     { { QStringLiteral("object"), QStringLiteral("counter") } },
                                     { { QStringLiteral("sonde/structured"), true } });
    const QJsonArray properties = r.value(QStringLiteral("structuredContent"))
                                          .toObject()
                                          .value(QStringLiteral("properties"))
                                          .toArray();
    bool found = false;
    for (const auto &p : properties) {
        if (p.toObject().value(QStringLiteral("name")) == QStringLiteral("count")) {
            found = true;
            EXPECT_EQ(p.toObject().value(QStringLiteral("value")), 0);
        }
    }
    EXPECT_TRUE(found) << resultText(r).toStdString();
    EXPECT_EQ(counter.lastThread.load(), &thread);
}

TEST_F(WorkerObjectsTest, SetWritesTheObjectOnItsThread)
{
    const QString t = text(QStringLiteral("object_set"),
                           { { QStringLiteral("object"), QStringLiteral("counter") },
                             { QStringLiteral("property"), QStringLiteral("count") },
                             { QStringLiteral("value"), 5 } });
    EXPECT_TRUE(t.endsWith(QStringLiteral("count = 5"))) << t.toStdString();
    EXPECT_EQ(counter.lastThread.load(), &thread);
}

TEST_F(WorkerObjectsTest, SetRenamesAWorkerObjectOnItsThread)
{
    // The name is written on its thread, and Sonde's copy follows it there (design 0119).
    const QString t = text(QStringLiteral("object_set"),
                           { { QStringLiteral("object"), QStringLiteral("counter") },
                             { QStringLiteral("property"), QStringLiteral("objectName") },
                             { QStringLiteral("value"), QStringLiteral("renamed") } });
    EXPECT_TRUE(t.endsWith(QStringLiteral("objectName = \"renamed\""))) << t.toStdString();
    QString written;
    QMetaObject::invokeMethod(
            &counter, [&] { written = counter.objectName(); }, Qt::BlockingQueuedConnection);
    EXPECT_EQ(written, QStringLiteral("renamed"));
    const QString found = text(QStringLiteral("object_inspect"),
                               { { QStringLiteral("object"), QStringLiteral("renamed") } });
    EXPECT_TRUE(found.contains(QStringLiteral("count: int = 0"))) << found.toStdString();
}

TEST_F(WorkerObjectsTest, ARenameOnItsThreadIsFollowed)
{
    // The name is read on its thread and kept current from there (design 0119).
    ASSERT_TRUE(text(QStringLiteral("object_tree"), { }).contains(QStringLiteral("#counter")));
    QMetaObject::invokeMethod(
            &counter, [this] { counter.setObjectName(QStringLiteral("renamed")); },
            Qt::BlockingQueuedConnection);
    const QString tree = text(QStringLiteral("object_tree"), { });
    EXPECT_TRUE(tree.contains(QStringLiteral("SondeTest::WorkerObject#renamed  (thread "
                                             "counter-thread")))
            << tree.toStdString();
    const QString t = text(QStringLiteral("object_inspect"),
                           { { QStringLiteral("object"), QStringLiteral("renamed") } });
    EXPECT_TRUE(t.contains(QStringLiteral("count: int = 0"))) << t.toStdString();
}

TEST_F(WorkerObjectsTest, AnObjectMovedToTheMainThreadIsReadAfterTheMove)
{
    // The worker moves the object here, then sets a relaxed flag, which orders nothing. This
    // thread sees the object as its own, and reads it: Sonde must order itself after the move
    // first (design 0077), or ThreadSanitizer reports the read on every run.
    QThread *const here = QThread::currentThread();
    QObject anchor; // stays on the worker thread, to wait for it at the end
    anchor.moveToThread(&thread);
    std::atomic<bool> moved = false;
    QMetaObject::invokeMethod(
            &counter,
            [&] {
                counter.moveToThread(here);
                moved.store(true, std::memory_order_relaxed);
            },
            Qt::QueuedConnection);
    while (!moved.load(std::memory_order_relaxed))
        QThread::yieldCurrentThread();

    const auto found = ObjectTree::find(QStringLiteral("#counter"));
    EXPECT_TRUE(found.has_value() && *found == &counter);
    const QString t = text(QStringLiteral("object_inspect"),
                           { { QStringLiteral("object"), QStringLiteral("counter") } });
    EXPECT_TRUE(t.contains(QStringLiteral("count: int = 0"))) << t.toStdString();

    // Back here from the worker thread, for the test to destroy: waiting for that thread also
    // orders its write of the flag before the flag goes.
    QMetaObject::invokeMethod(
            &anchor, [&] { anchor.moveToThread(here); }, Qt::BlockingQueuedConnection);
}

TEST_F(WorkerObjectsTest, InvokeCallsTheMethodOnItsThread)
{
    const QString t = text(QStringLiteral("object_invoke"),
                           { { QStringLiteral("object"), QStringLiteral("counter") },
                             { QStringLiteral("method"), QStringLiteral("bump") },
                             { QStringLiteral("args"), QJsonArray{ 3 } } });
    EXPECT_EQ(t, QStringLiteral("Invoked bump(int) -> 3"));
    EXPECT_EQ(counter.lastThread.load(), &thread);
}

// Design 0195: a worker object's cut return value is kept on the tools' thread, and read
// there.
TEST_F(WorkerObjectsTest, AWorkerObjectsCutReturnValueIsKept)
{
    const QJsonObject r =
            client->callToolWithMeta(QStringLiteral("object_invoke"),
                                     { { QStringLiteral("object"), QStringLiteral("counter") },
                                       { QStringLiteral("method"), QStringLiteral("repeated") },
                                       { QStringLiteral("args"), QJsonArray{ 2500 } } },
                                     { { QStringLiteral("sonde/structured"), true } });
    EXPECT_EQ(counter.lastThread.load(), &thread);
    const QString id = r.value(QStringLiteral("structuredContent"))
                               .toObject()
                               .value(QStringLiteral("kept"))
                               .toString();
    ASSERT_FALSE(id.isEmpty()) << QJsonDocument(r).toJson().toStdString();
    const QString rest = text(QStringLiteral("object_inspect"),
                              { { QStringLiteral("object"), id },
                                { QStringLiteral("property"), QStringLiteral("value") },
                                { QStringLiteral("from"), 2000 } });
    EXPECT_TRUE(rest.startsWith(QStringLiteral("value: string, characters 2000-2499 of 2500")))
            << rest.toStdString();
    EXPECT_FALSE(rest.contains(QStringLiteral("thread:"))) << rest.toStdString();
}

TEST_F(WorkerObjectsTest, APropertySpecDoesNotReadAWorkerObject)
{
    // Matching [count=0] would read the property from the main thread: it doesn't match.
    const QJsonObject r = client->callTool(
            QStringLiteral("object_inspect"),
            { { QStringLiteral("object"), QStringLiteral("SondeTest::WorkerObject[count=0]") } });
    EXPECT_TRUE(r.value(QStringLiteral("isError")).toBool()) << resultText(r).toStdString();
    EXPECT_EQ(counter.lastThread.load(), nullptr);
}

TEST_F(WorkerObjectsTest, AWatchRecordsEmissionsOnTheEmittingThread)
{
    const QJsonObject watch =
            client->callTool(QStringLiteral("signal_watch"),
                             { { QStringLiteral("object"), QStringLiteral("counter") },
                               { QStringLiteral("signal"), QStringLiteral("counted") } })
                    .value(QStringLiteral("structuredContent"))
                    .toObject();
    ASSERT_TRUE(watch.contains(QStringLiteral("watch")));
    QMetaObject::invokeMethod(&counter, [this] { counter.setCount(7); }, Qt::QueuedConnection);
    const QString events =
            text(QStringLiteral("event_wait"),
                 { { QStringLiteral("sources"), QJsonArray{ QStringLiteral("signals") } },
                   { QStringLiteral("sinceSequence"), watch.value(QStringLiteral("lastSequence")) },
                   { QStringLiteral("timeoutMs"), 5000 } });
    EXPECT_TRUE(events.contains(QStringLiteral("(thread counter-thread) counted(7)")))
            << events.toStdString();
    EXPECT_FALSE(text(QStringLiteral("signal_unwatch"),
                      { { QStringLiteral("watch"), watch.value(QStringLiteral("watch")) } })
                         .isEmpty());
}

TEST_F(WorkerObjectsTest, ASnapshotShowsAWorkerObjectWithoutReadingIt)
{
    const QString t = text(QStringLiteral("state_snapshot"), { });
    EXPECT_FALSE(t.isEmpty());
    EXPECT_EQ(counter.lastThread.load(), nullptr) << t.toStdString();
}

TEST_F(WorkerObjectsTest, StateWaitAndStateRecordRefuseAWorkerObject)
{
    const QJsonObject wait =
            client->callTool(QStringLiteral("state_wait"),
                             { { QStringLiteral("object"), QStringLiteral("counter") },
                               { QStringLiteral("property"), QStringLiteral("count") },
                               { QStringLiteral("equals"), 1 },
                               { QStringLiteral("timeoutMs"), 100 } });
    EXPECT_TRUE(resultText(wait).contains(QStringLiteral("lives on thread counter-thread")))
            << resultText(wait).toStdString();
    const QJsonObject record = client->callTool(
            QStringLiteral("state_record"),
            { { QStringLiteral("objects"),
                QJsonObject{ { QStringLiteral("c"), QStringLiteral("counter") } } },
              { QStringLiteral("series"), QJsonArray{ QStringLiteral("c.count") } },
              { QStringLiteral("durationMs"), 100 } });
    EXPECT_TRUE(record.value(QStringLiteral("isError")).toBool())
            << resultText(record).toStdString();
    EXPECT_TRUE(resultText(record).contains(QStringLiteral("lives on another thread")))
            << resultText(record).toStdString();
    EXPECT_EQ(counter.lastThread.load(), nullptr);
}

TEST(WorkerObjects, AnObjectOnAThreadWithoutAnEventLoopFailsClearly)
{
    NoLoopThread thread;
    thread.setObjectName(QStringLiteral("busy-loop"));
    thread.start();
    auto *stuck = new WorkerObject(QStringLiteral("stuck"));
    stuck->moveToThread(&thread);
    ObjectTree::addRootsProvider(provider(), [stuck] { return QObjectList{ stuck }; });
    Server server;
    ServerLimits limits;
    limits.guiResponseTimeout = std::chrono::milliseconds(300);
    server.setLimits(limits);
    installIntrospectionTools(server);
    const QString name = uniqueName(QStringLiteral("noloop"));
    ASSERT_TRUE(server.listenLocal(name));
    LocalClient client(name);
    client.initialize();

    // Its name is read only on its thread, which never runs the read (design 0119): the tree
    // says so, and a lookup by name says why it finds nothing.
    const QString tree = client.callToolText(QStringLiteral("object_tree"), { });
    EXPECT_TRUE(tree.contains(QStringLiteral(
            "SondeTest::WorkerObject  (thread busy-loop, which didn't run Sonde's request for "
            "its name: name unknown; its children aren't listed)")))
            << tree.toStdString();
    const QJsonObject byName =
            client.callTool(QStringLiteral("object_inspect"),
                            { { QStringLiteral("object"), QStringLiteral("stuck") } });
    EXPECT_TRUE(byName.value(QStringLiteral("isError")).toBool());
    EXPECT_TRUE(resultText(byName).contains(
            QStringLiteral("No object matches 'stuck'. Objects on thread busy-loop have no name "
                           "Sonde could read")))
            << resultText(byName).toStdString();

    const QJsonObject r = client.callTool(
            QStringLiteral("object_inspect"),
            { { QStringLiteral("object"), QStringLiteral("SondeTest::WorkerObject") } });
    EXPECT_TRUE(r.value(QStringLiteral("isError")).toBool());
    EXPECT_TRUE(resultText(r).contains(
            QStringLiteral("lives on thread busy-loop, which didn't run the request within 0.3 s")))
            << resultText(r).toStdString();
    // A watch is connected on the object's thread too, where its signals are emitted.
    const QJsonObject watch = client.callTool(
            QStringLiteral("signal_watch"),
            { { QStringLiteral("object"), QStringLiteral("SondeTest::WorkerObject") },
              { QStringLiteral("signal"), QStringLiteral("counted") } });
    EXPECT_TRUE(watch.value(QStringLiteral("isError")).toBool());
    EXPECT_TRUE(resultText(watch).contains(
            QStringLiteral("lives on thread busy-loop, which didn't run the request within 0.3 s")))
            << resultText(watch).toStdString();

    ObjectTree::addRootsProvider(provider(), [] { return QObjectList{ }; });
    thread.finish();
    thread.wait();
    delete stuck; // its thread has ended, so it can be deleted here, with the request it holds
}

TEST(WorkerObjects, AWatchStillWaitingForItsThreadOutlivesTheServer)
{
    // The watch waits for its object's thread, which never runs the request. The main thread
    // blocks, so the worker answers the call early, and its context outlives the server, and
    // the source that was its watchers' parent. The time limit then gives up on them: it
    // deletes them once, not after the source did (found by the chaos test, under TSan).
    NoLoopThread thread;
    thread.setObjectName(QStringLiteral("busy-loop"));
    thread.start();
    auto *stuck = new WorkerObject(QStringLiteral("stuck"));
    stuck->moveToThread(&thread);
    std::atomic<bool> looked{ false }; // the handler, on this thread, looked the object up
    ObjectTree::addRootsProvider(provider(), [stuck, &looked] {
        looked = true;
        return QObjectList{ stuck };
    });
    {
        auto server = std::make_unique<Server>(ServerThreading::WorkerThread);
        ServerLimits limits;
        limits.guiResponseTimeout = std::chrono::milliseconds(1500);
        limits.blockedCallTimeout = std::chrono::milliseconds(100);
        server->setLimits(limits);
        installIntrospectionTools(*server);
        const QString name = uniqueName(QStringLiteral("noloop-gone"));
        ASSERT_TRUE(server->listenLocal(name));
        LocalClient client(name);
        client.initialize();
        looked = false;
        const int id = client.sendRequest(
                QStringLiteral("tools/call"),
                { { QStringLiteral("name"), QStringLiteral("signal_watch") },
                  { QStringLiteral("arguments"),
                    QJsonObject{ { QStringLiteral("object"), QStringLiteral("stuck") },
                                 { QStringLiteral("signal"), QStringLiteral("counted") } } } });
        ASSERT_GT(id, 0);
        // The watch is made, and waits for busy-loop; then the main thread blocks.
        // The handler runs on this thread, so once it has looked, it has returned.
        ASSERT_TRUE(waitUntil([&looked] { return looked.load(); }));
        QThread::msleep(600); // blocked past blockedCallTimeout, and its 200 ms check
        const QJsonObject early = client.waitForResponse(id);
        EXPECT_TRUE(early.value(QStringLiteral("result"))
                            .toObject()
                            .value(QStringLiteral("isError"))
                            .toBool())
                << QJsonDocument(early).toJson().toStdString();
        server.reset();
        spin(1700); // past the time limit, which gives up on the watch
    }

    ObjectTree::addRootsProvider(provider(), [] { return QObjectList{ }; });
    thread.finish();
    thread.wait();
    delete stuck;
}

namespace {

/// @brief Evaluates property bindings on its thread, over and over, from a timer: while one
///        is evaluated, a read of an object's name from another thread would register itself
///        in it (design 0119).
class BindingChurner : public QObject
{
public:
    /// @brief Starts the timer; on the object's thread.
    void start()
    {
        m_sum.setBinding([this] { return m_input.value() + 1; });
        m_timer = new QTimer(this);
        connect(m_timer, &QTimer::timeout, this, [this] {
            for (int i = 0; i < 1000; ++i) {
                m_input = m_input.value() + 1;
                (void)m_sum.value(); // bindings are lazy: reading evaluates it
            }
        });
        m_timer->start(0);
    }

private:
    QProperty<int> m_input; ///< What the binding reads.
    QProperty<int> m_sum; ///< Bound to it.
    QTimer *m_timer = nullptr; ///< Ticks as often as the loop runs.
};

/// @brief A server with the introspection tools, listening, and a client of it.
struct ServedTree
{
    ServedTree()
    {
        installIntrospectionTools(server);
        const QString name = uniqueName(QStringLiteral("names"));
        EXPECT_TRUE(server.listenLocal(name));
        client = std::make_unique<LocalClient>(name);
        client->initialize();
    }

    Server server; ///< Under test.
    std::unique_ptr<LocalClient> client; ///< Connected.
};

} // namespace

TEST(WorkerObjects, AThreadNotYetRunningItsEventsIsAskedAnyway)
{
    // A QThread makes its event dispatcher on its own thread, just after start() returns:
    // until then it has none, and Sonde once took that for a thread that never would.
    QThread thread;
    thread.setObjectName(QStringLiteral("late"));
    auto *late = new QObject;
    late->setObjectName(QStringLiteral("lateObject"));
    late->moveToThread(&thread);
    ASSERT_EQ(thread.eventDispatcher(), nullptr);
    Detail::ObjectNames::get().watch(late);
    EXPECT_EQ(Detail::ObjectNames::get().state(late), Detail::ObjectNames::State::Coming);
    thread.start();
    const QDeadlineTimer limit(30000);
    while (Detail::ObjectNames::get().state(late) == Detail::ObjectNames::State::Coming
           && !limit.hasExpired())
        QThread::yieldCurrentThread();
    EXPECT_EQ(Detail::ObjectNames::get().state(late), Detail::ObjectNames::State::Known);
    EXPECT_EQ(Detail::nameOf(late), QStringLiteral("lateObject"));
    QMetaObject::invokeMethod(late, [late] { delete late; }, Qt::BlockingQueuedConnection);
    thread.quit();
    thread.wait();
}

TEST(WorkerObjects, AThreadMadeByAWorkerIsNamedFromItsCopy)
{
    // The QThread object belongs to the worker that made it, which may rename it at any
    // time: the main thread reads the copy, never the name itself (ThreadSanitizer's test).
    QThread owner;
    owner.start();
    QObject onOwner; // runs the owner's work: the QThread object itself is this thread's
    onOwner.moveToThread(&owner);
    QThread *inner = nullptr;
    auto *object = new QObject;
    object->setObjectName(QStringLiteral("innerObject"));
    QMetaObject::invokeMethod(
            &onOwner,
            [&inner] {
                inner = new QThread; // NOLINT(cppcoreguidelines-owning-memory): deleted below
                inner->setObjectName(QStringLiteral("inner-1"));
                inner->start();
            },
            Qt::BlockingQueuedConnection);
    ASSERT_EQ(inner->thread(), &owner);
    object->moveToThread(inner);
    const QPointer<QObject> exposed(object);
    ObjectTree::addRootsProvider(QStringLiteral("test-inner"), [exposed] {
        return exposed ? QObjectList{ exposed.data() } : QObjectList{ };
    });
    const auto unregister =
            qScopeGuard([] { ObjectTree::addRootsProvider(QStringLiteral("test-inner"), { }); });
    ServedTree served;
    QString tree = served.client->callToolText(QStringLiteral("object_tree"), { });
    EXPECT_TRUE(tree.contains(QStringLiteral("QObject#innerObject  (thread inner-1;")))
            << tree.toStdString();
    // Renamed on its owner's thread, while the main thread reads: the copy follows.
    QMetaObject::invokeMethod(
            &onOwner, [inner] { inner->setObjectName(QStringLiteral("inner-2")); },
            Qt::BlockingQueuedConnection);
    tree = served.client->callToolText(QStringLiteral("object_tree"), { });
    EXPECT_TRUE(tree.contains(QStringLiteral("QObject#innerObject  (thread inner-2;")))
            << tree.toStdString();
    QMetaObject::invokeMethod(object, [object] { delete object; }, Qt::BlockingQueuedConnection);
    QMetaObject::invokeMethod(
            &onOwner,
            [inner] {
                inner->quit();
                inner->wait();
                delete inner; // NOLINT(cppcoreguidelines-owning-memory)
            },
            Qt::BlockingQueuedConnection);
    owner.quit();
    owner.wait();
}

TEST(WorkerObjects, ABindingOnTheWorkerIsLeftAlone)
{
    // ThreadSanitizer's test: the old read registered the name in the worker's binding.
    // Sonde is installed before the threads start, as an application's would be: installing
    // it registers a Qt callback, whose table no running thread may be using meanwhile.
    ServedTree served;
    QThread thread;
    thread.setObjectName(QStringLiteral("churning"));
    thread.start();
    auto *churner = new BindingChurner;
    churner->setObjectName(QStringLiteral("churner"));
    churner->moveToThread(&thread);
    QMetaObject::invokeMethod(churner, [churner] { churner->start(); }, Qt::QueuedConnection);
    const QPointer<QObject> exposed(churner);
    ObjectTree::addRootsProvider(provider(), [exposed] {
        return exposed ? QObjectList{ exposed.data() } : QObjectList{ };
    });
    {
        for (int i = 0; i < 20; ++i) {
            const QString tree = served.client->callToolText(QStringLiteral("object_tree"), { });
            EXPECT_TRUE(tree.contains(QStringLiteral("#churner  (thread churning")))
                    << tree.toStdString();
            EXPECT_TRUE(served.client
                                ->callToolText(
                                        QStringLiteral("object_inspect"),
                                        { { QStringLiteral("object"), QStringLiteral("churner") } })
                                .contains(QStringLiteral("thread: churning")));
        }
    }
    ObjectTree::addRootsProvider(provider(), [] { return QObjectList{ }; });
    QMetaObject::invokeMethod(churner, [churner] { delete churner; }, Qt::BlockingQueuedConnection);
    thread.quit();
    thread.wait();
}

TEST(WorkerObjects, AnObjectMovingBetweenWorkersKeepsItsName)
{
    // The chaos test's race (1.17.0): a worker moved from one worker thread to another while
    // the main thread matched it by name.
    // Sonde is installed before the threads start, as an application's would be: installing
    // it registers a Qt callback, whose table no running thread may be using meanwhile.
    ServedTree served;
    QThread left;
    QThread right;
    left.setObjectName(QStringLiteral("left"));
    right.setObjectName(QStringLiteral("right"));
    left.start();
    right.start();
    auto *mover = new QObject;
    mover->setObjectName(QStringLiteral("mover"));
    mover->moveToThread(&left);
    std::atomic<bool> stop = false;
    std::atomic<int> moves = 0;
    // Hops posted and not yet finished: the threads may quit only when there are none, or a
    // hop would post to a thread that is destroying its event dispatcher.
    std::atomic<int> inFlight = 0;
    // Each move is made on the object's own thread, and posts the next to wherever it went.
    std::function<void()> hop;
    hop = [&] {
        if (!stop) {
            QThread *to = mover->thread() == &left ? &right : &left;
            mover->moveToThread(to);
            ++moves;
            ++inFlight;
            QMetaObject::invokeMethod(mover, hop, Qt::QueuedConnection);
        }
        --inFlight;
    };
    const QPointer<QObject> exposed(mover);
    ObjectTree::addRootsProvider(provider(), [exposed] {
        return exposed ? QObjectList{ exposed.data() } : QObjectList{ };
    });
    ++inFlight;
    QMetaObject::invokeMethod(mover, hop, Qt::QueuedConnection);
    {
        for (int i = 0; i < 20; ++i) {
            // A lookup by name: matches() reads the name before anything orders it after a
            // move, as in the chaos test.
            const QString t = served.client->callToolText(
                    QStringLiteral("object_inspect"),
                    { { QStringLiteral("object"), QStringLiteral("mover") } });
            EXPECT_TRUE(t.contains(QStringLiteral("QObject#mover"))) << t.toStdString();
        }
    }
    stop = true;
    // The last hop posted sees stop and posts no more.
    while (inFlight.load() != 0)
        QThread::yieldCurrentThread();
    ObjectTree::addRootsProvider(provider(), [] { return QObjectList{ }; });
    for (QThread *t : { &left, &right }) {
        t->quit();
        t->wait();
    }
    EXPECT_GT(moves.load(), 0);
    delete mover; // both threads have ended
}

namespace {

/// @brief A tools/call request for @p tool with @p arguments.
QJsonObject toolCall(const QString &tool, const QJsonObject &arguments)
{
    return { { QStringLiteral("name"), tool }, { QStringLiteral("arguments"), arguments } };
}

} // namespace

TEST(WorkerObjects, ACallMadeWhileAnotherWaitsForANameWaitsWithIt)
{
    // Two calls sent together, as an agent's parallel calls are: the first waits for a new
    // worker object's name, and the second, which names it, once ran at once without it.
    ServedTree served;
    QThread thread; // not started yet: the request for the name waits in its queue
    thread.setObjectName(QStringLiteral("late"));
    auto *late = new QObject;
    late->setObjectName(QStringLiteral("lateObject"));
    late->moveToThread(&thread);
    ObjectTree::addRootsProvider(provider(), [late] { return QObjectList{ late }; });
    const int tree = served.client->sendRequest(QStringLiteral("tools/call"),
                                                toolCall(QStringLiteral("object_tree"), { }));
    const int inspect = served.client->sendRequest(
            QStringLiteral("tools/call"),
            toolCall(QStringLiteral("object_inspect"),
                     { { QStringLiteral("object"), QStringLiteral("lateObject") } }));
    // Both reach the server and wait (if the second came later, it would find the name in:
    // this can't fail for a slow machine, only miss the case).
    spin(300);
    thread.start();
    const QJsonObject inspected = served.client->waitForResponse(inspect, 10000);
    EXPECT_TRUE(resultText(inspected.value(QStringLiteral("result")).toObject())
                        .contains(QStringLiteral("QObject#lateObject")))
            << QJsonDocument(inspected).toJson().toStdString();
    EXPECT_TRUE(served.client->waitForResponse(tree, 10000).contains(QStringLiteral("result")));
    ObjectTree::addRootsProvider(provider(), [] { return QObjectList{ }; });
    QMetaObject::invokeMethod(late, [late] { delete late; }, Qt::BlockingQueuedConnection);
    thread.quit();
    thread.wait();
}

TEST(WorkerObjects, WaitingForANameLeavesTheCallTimeToStart)
{
    // The start limit counts from when the call was posted; the wait for a name counts from
    // when the main thread starts it. A main thread late to it, and a wait of half the whole
    // limit, made a call that would have started in time fail as "not responding".
    Server server(ServerThreading::WorkerThread);
    ServerLimits limits;
    limits.guiResponseTimeout = std::chrono::milliseconds(3000);
    server.setLimits(limits);
    installIntrospectionTools(server);
    const QString name = uniqueName(QStringLiteral("names-limit"));
    ASSERT_TRUE(server.listenLocal(name));
    LocalClient client(name);
    client.initialize();
    NoLoopThread thread; // never answers the request for the name
    thread.setObjectName(QStringLiteral("busy-loop"));
    thread.start();
    auto *stuck = new QObject;
    stuck->moveToThread(&thread);
    ObjectTree::addRootsProvider(provider(), [stuck] { return QObjectList{ stuck }; });
    const int id = client.sendRequest(QStringLiteral("tools/call"),
                                      toolCall(QStringLiteral("object_tree"), { }));
    // The main thread is late to the call by 60% of the limit: once it starts it, a wait of
    // half the limit would take it past the limit; half of what is left doesn't.
    QThread::msleep(1800);
    const QJsonObject r = client.waitForResponse(id, 10000);
    const QString text = resultText(r.value(QStringLiteral("result")).toObject());
    EXPECT_TRUE(text.contains(QStringLiteral("thread busy-loop"))) << text.toStdString();
    EXPECT_FALSE(
            r.value(QStringLiteral("result")).toObject().value(QStringLiteral("isError")).toBool())
            << text.toStdString();
    ObjectTree::addRootsProvider(provider(), [] { return QObjectList{ }; });
    thread.finish();
    thread.wait();
    delete stuck;
}

TEST(WorkerObjects, AnObjectAtAGoneObjectsAddressIsAskedItsOwnName)
{
    // An object destroyed before its destroyed was connected left its entry behind, and the
    // next object at its address was given its name. Its connection is taken away here, as
    // if it had died in that moment, and the next object made in the same place.
    QThread thread;
    thread.start();
    auto *runner = new QObject; // runs work on the thread
    runner->moveToThread(&thread);
    const auto onThread = [runner](const std::function<void()> &work) {
        QMetaObject::invokeMethod(runner, work, Qt::BlockingQueuedConnection);
    };
    alignas(QObject) std::array<std::byte, sizeof(QObject)> place{ };
    auto &names = Detail::ObjectNames::get();
    const auto knownAs = [&names](const QObject *o, const QString &expected) {
        const QDeadlineTimer limit(30000);
        while (names.state(o) == Detail::ObjectNames::State::Coming && !limit.hasExpired())
            spin(5);
        return names.name(o).value_or(QStringLiteral("(none)")) == expected;
    };
    QObject *first = nullptr;
    onThread([&] {
        first = new (place.data()) QObject; // NOLINT(cppcoreguidelines-owning-memory)
        first->setObjectName(QStringLiteral("first"));
    });
    names.watch(first);
    EXPECT_TRUE(knownAs(first, QStringLiteral("first")));
    onThread([&] {
        QObject::disconnect(first, &QObject::destroyed, first, nullptr);
        first->~QObject();
    });
    QObject *second = nullptr;
    onThread([&] {
        second = new (place.data()) QObject; // NOLINT(cppcoreguidelines-owning-memory)
        second->setObjectName(QStringLiteral("second"));
    });
    ASSERT_EQ(static_cast<void *>(second), static_cast<void *>(first));
    names.watch(second);
    EXPECT_TRUE(knownAs(second, QStringLiteral("second")))
            << names.name(second).value_or(QStringLiteral("(none)")).toStdString();
    onThread([&] { second->~QObject(); });
    QMetaObject::invokeMethod(runner, [runner] { delete runner; }, Qt::BlockingQueuedConnection);
    thread.quit();
    thread.wait();
}

TEST(ObjectSpecs, ABareNameWithDotsIsAnObjectName)
{
    Server server;
    installIntrospectionTools(server);
    const QString name = uniqueName(QStringLiteral("dotted"));
    ASSERT_TRUE(server.listenLocal(name));
    const TestObject stage(QCoreApplication::instance(), QStringLiteral("s1.video.1.decode"));
    LocalClient client(name);
    client.initialize();
    const QString t =
            client.callToolText(QStringLiteral("object_inspect"),
                                { { QStringLiteral("object"), QStringLiteral("s1.video.1.decode") },
                                  { QStringLiteral("methods"), false } });
    EXPECT_TRUE(t.contains(QStringLiteral("#s1.video.1.decode"))) << t.toStdString();
    const QString bad =
            client.callToolText(QStringLiteral("object_inspect"),
                                { { QStringLiteral("object"), QStringLiteral("a b[") } });
    EXPECT_TRUE(bad.contains(QStringLiteral("is written '#name'"))) << bad.toStdString();
}

TEST_F(WorkerObjectsTest, InspectListsAWorkerSignalsConnectionsWithoutReadingOtherThreads)
{
    // Read on the worker's thread (design 0125): a receiver of this thread is only an id.
    const QObject listener;
    QObject::connect(&counter, &WorkerObject::counted, &listener, &QObject::deleteLater,
                     Qt::QueuedConnection);
    const QString t = text(QStringLiteral("object_inspect"),
                           { { QStringLiteral("object"), QStringLiteral("counter") },
                             { QStringLiteral("filter"), QStringLiteral("counted") },
                             { QStringLiteral("connections"), true } });
    EXPECT_TRUE(t.contains(QStringLiteral("    -> %1 an object of another thread\n")
                                   .arg(ObjectTree::idFor(&listener)))
                || t.endsWith(QStringLiteral("    -> %1 an object of another thread")
                                      .arg(ObjectTree::idFor(&listener))))
            << t.toStdString();
}
