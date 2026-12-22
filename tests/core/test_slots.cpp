// The slots each signal ran (design 0103): signal_trace_start and signal_watch with `slots`.

#include <sonde/eventsource.h>
#include <sonde/introspectiontools.h>
#include <sonde/objecttree.h>
#include <sonde/server.h>

#include "signalcapture_p.h"
#include "signalspy_p.h"
#include "testobject.h"
#include "testsupport.h"
#include "workerobject.h"

#include <QtCore/QEventLoop>
#include <QtCore/QJsonDocument>
#include <QtCore/QPointer>
#include <QtCore/QScopeGuard>
#include <QtCore/QSemaphore>
#include <QtCore/QThread>
#include <QtCore/QTimer>

#include <algorithm>
#include <array>
#include <atomic>
#include <functional>
#include <memory>
#include <new>
#include <thread>

#include <gtest/gtest.h>

using namespace Sonde;
using namespace SondeTest;

namespace {

/// @brief A receiver whose slots tests connect by name or by method.
class Receiver : public QObject
{
    Q_OBJECT
public:
    /// @brief Named @p name, under @p parent.
    explicit Receiver(const QString &name, QObject *parent = nullptr) : QObject(parent)
    {
        setObjectName(name);
    }

    int calls = 0; ///< Calls of any slot.
    std::function<void()> then; ///< Run by each slot, after counting.

public Q_SLOTS:
    /// @brief Counts, then runs `then`.
    void onPoked()
    {
        ++calls;
        if (then)
            then();
    }
    /// @brief Connected by connectSlotsByName() to an object called "emitter".
    void on_emitter_poked() { ++calls; }
    /// @brief A virtual slot, for its name (design 0113).
    virtual void onPokedVirtually() { calls += 2; }

Q_SIGNALS:
    /// @brief Emitted by tests' slots, to be followed.
    void relayed();
};

/// @brief Counts the MetaCall events that reach its object.
class MetaCallCounter : public QObject
{
public:
    int seen = 0; ///< MetaCall events seen.
    /// @brief Counts.
    bool eventFilter(QObject * /*watched*/, QEvent *event) override
    {
        if (event->type() == QEvent::MetaCall)
            ++seen;
        return false;
    }
};

/// @brief Fixture: the tools, a client, an "emitter" under the application.
class SlotsTest : public ::testing::Test
{
protected:
    /// @brief Installs the tools, creates the object, connects a client.
    void SetUp() override
    {
        if (!Detail::signalSpyCallbackSet())
            GTEST_SKIP() << "this Qt doesn't export qt_signal_spy_callback_set";
        name = uniqueName(QStringLiteral("slots"));
        installIntrospectionTools(server);
        ASSERT_TRUE(server.listenLocal(name));
        emitter = new TestObject(QCoreApplication::instance(), QStringLiteral("emitter"));
        client = std::make_unique<LocalClient>(name);
        client->initialize();
    }

    /// @brief Deletes the object.
    void TearDown() override { delete emitter; }

    /// @brief Starts a trace with slots on @p spec; returns its whole result.
    QJsonObject start(const QString &spec = QStringLiteral("emitter"), QJsonObject extra = { })
    {
        extra.insert(QStringLiteral("object"), spec);
        extra.insert(QStringLiteral("slots"), true);
        return client->callTool(QStringLiteral("signal_trace_start"), extra);
    }
    /// @brief The structured content of @p result.
    static QJsonObject content(const QJsonObject &result)
    {
        return result.value(QStringLiteral("structuredContent")).toObject();
    }
    /// @brief Stops trace @p started; returns the whole result.
    QJsonObject stop(const QJsonObject &started)
    {
        spin(30); // queued deliveries
        return client->callTool(
                QStringLiteral("signal_trace_stop"),
                { { QStringLiteral("trace"), content(started).value(QStringLiteral("trace")) } });
    }
    /// @brief The "signals" events since @p started, of @p category, as their data.
    QList<QJsonObject> events(const QJsonObject &started,
                              const QString &category = QStringLiteral("trace"))
    {
        const QJsonObject r = client->callTool(
                QStringLiteral("event_read"),
                { { QStringLiteral("sources"), QJsonArray{ QStringLiteral("signals") } },
                  { QStringLiteral("sinceSequence"),
                    content(started).value(QStringLiteral("lastSequence")) },
                  { QStringLiteral("limit"), 500 } });
        QList<QJsonObject> found;
        for (const auto &e : content(r).value(QStringLiteral("events")).toArray()) {
            if (e.toObject().value(QStringLiteral("category")).toString() == category)
                found << e.toObject().value(QStringLiteral("data")).toObject();
        }
        return found;
    }
    /// @brief Of @p all, the deliveries, by number: each is recorded as it ends.
    static QList<QJsonObject> deliveries(const QList<QJsonObject> &all)
    {
        QList<QJsonObject> found;
        for (const QJsonObject &e : all) {
            if (e.contains(QStringLiteral("delivery")))
                found << e;
        }
        std::sort(found.begin(), found.end(), [](const QJsonObject &a, const QJsonObject &b) {
            return a.value(QStringLiteral("delivery")).toInteger()
                    < b.value(QStringLiteral("delivery")).toInteger();
        });
        return found;
    }
    /// @brief Of @p all, the emissions of @p signature.
    static QList<QJsonObject> emissions(const QList<QJsonObject> &all, const QString &signature)
    {
        QList<QJsonObject> found;
        for (const QJsonObject &e : all) {
            if (e.value(QStringLiteral("signal")).toString() == signature)
                found << e;
        }
        return found;
    }
    /// @brief @p list as text, for failure messages.
    static std::string dump(const QList<QJsonObject> &list)
    {
        QJsonArray array;
        for (const QJsonObject &o : list)
            array.append(o);
        return QJsonDocument(array).toJson().toStdString();
    }

    Server server; ///< Server under test.
    QString name; ///< Local socket name.
    TestObject *emitter = nullptr; ///< "emitter", child of the application.
    std::unique_ptr<LocalClient> client; ///< Initialized client.
};

/// @brief A thread with an event loop, stopped and waited for when it goes.
class Worker : public QThread
{
public:
    /// @brief Starts a thread called @p name.
    explicit Worker(const QString &name)
    {
        setObjectName(name);
        start();
    }
    Q_DISABLE_COPY_MOVE(Worker)
    /// @brief Stops it.
    ~Worker() override
    {
        quit();
        wait();
    }
};

} // namespace

TEST_F(SlotsTest, ADirectMethodSlotIsRecordedAndADirectFunctionIsNot)
{
    Receiver receiver(QStringLiteral("receiver"));
    QObject::connect(emitter, SIGNAL(poked()), &receiver, SLOT(onPoked()));
    QObject::connect(emitter, &TestObject::poked, &receiver, [] { });
    Receiver later(QStringLiteral("later"));
    QObject::connect(
            emitter, &TestObject::poked, &later, [&later] { ++later.calls; }, Qt::QueuedConnection);

    const QJsonObject started = start();
    EXPECT_TRUE(resultText(started).contains(QStringLiteral(
            "Direct connections to member-function pointers and lambdas aren't seen")))
            << resultText(started).toStdString();
    EXPECT_TRUE(content(started)
                        .value(QStringLiteral("slots"))
                        .toObject()
                        .value(QStringLiteral("recorded"))
                        .toBool());
    emitter->poke();
    const QJsonObject stopped = stop(started);
    EXPECT_EQ(receiver.calls, 1);
    EXPECT_EQ(later.calls, 1);

    const QList<QJsonObject> all = events(started);
    const QList<QJsonObject> poked = emissions(all, QStringLiteral("poked()"));
    ASSERT_EQ(poked.size(), 1) << dump(all);
    const qint64 number = poked.at(0).value(QStringLiteral("emission")).toInteger();
    // Counted during the emission, for the summary only (design 0107).
    EXPECT_FALSE(poked.at(0).contains(QStringLiteral("connected"))) << dump(all);
    EXPECT_EQ(poked.at(0).value(QStringLiteral("thread")).toString(), QStringLiteral("main"));

    const QList<QJsonObject> runs = deliveries(all);
    ASSERT_EQ(runs.size(), 2) << dump(all);
    EXPECT_EQ(runs.at(0).value(QStringLiteral("connection")).toString(), QStringLiteral("direct"));
    EXPECT_EQ(runs.at(0).value(QStringLiteral("slot")).toString(), QStringLiteral("onPoked()"));
    EXPECT_EQ(runs.at(0).value(QStringLiteral("from")).toInteger(), number);
    EXPECT_EQ(runs.at(0).value(QStringLiteral("in")).toInteger(), number);
    EXPECT_EQ(runs.at(0).value(QStringLiteral("object")).toString(), ObjectTree::idFor(&receiver));
    EXPECT_EQ(runs.at(1).value(QStringLiteral("connection")).toString(), QStringLiteral("queued"));
    EXPECT_TRUE(runs.at(1).value(QStringLiteral("slot")).isNull());
    EXPECT_TRUE(runs.at(1).contains(QStringLiteral("function")));
    EXPECT_EQ(runs.at(1).value(QStringLiteral("from")).toInteger(), number);
    EXPECT_EQ(runs.at(1).value(QStringLiteral("in")).toInteger(), 0);
    EXPECT_GE(runs.at(1).value(QStringLiteral("ms")).toDouble(), 0.0);

    const QString summary = resultText(stopped);
    EXPECT_TRUE(summary.contains(QStringLiteral("By cause, each under what caused it:")))
            << summary.toStdString();
    EXPECT_TRUE(summary.contains(QStringLiteral(
            "Direct connections to member-function pointers and lambdas aren't seen")))
            << summary.toStdString();
    const QJsonArray rows = content(stopped).value(QStringLiteral("slots")).toArray();
    EXPECT_EQ(rows.size(), 2);
    const QJsonObject signalRow =
            content(stopped).value(QStringLiteral("signals")).toArray().at(0).toObject();
    EXPECT_EQ(signalRow.value(QStringLiteral("connected")).toInt(), 3);
    EXPECT_EQ(signalRow.value(QStringLiteral("unseen")).toInt(), 1);
    EXPECT_FALSE(signalRow.contains(QStringLiteral("atMost")));
    // The trace_end event says it as a line: "3 connected: 1 direct, 1 queued, 1 not seen".
}

TEST_F(SlotsTest, DesignersAutoConnectedSlotsAreDirectSlots)
{
    Receiver receiver(QStringLiteral("form"), QCoreApplication::instance());
    emitter->setParent(&receiver); // connectSlotsByName() looks at the children
    QMetaObject::connectSlotsByName(&receiver);
    const QJsonObject started = start();
    emitter->poke();
    stop(started);
    emitter->setParent(QCoreApplication::instance());
    const QList<QJsonObject> runs = deliveries(events(started));
    ASSERT_EQ(runs.size(), 1) << dump(runs);
    EXPECT_EQ(runs.at(0).value(QStringLiteral("slot")).toString(),
              QStringLiteral("on_emitter_poked()"));
    EXPECT_EQ(runs.at(0).value(QStringLiteral("connection")).toString(), QStringLiteral("direct"));
}

TEST_F(SlotsTest, SondesOwnConnectionsAreNeitherRecordedNorCounted)
{
    // A plain trace and a watch connect to the same signal as the trace with slots.
    const QJsonObject plain =
            client->callTool(QStringLiteral("signal_trace_start"),
                             { { QStringLiteral("object"), QStringLiteral("emitter") } });
    ASSERT_FALSE(plain.value(QStringLiteral("isError")).toBool());
    ASSERT_FALSE(client->callTool(QStringLiteral("signal_watch"),
                                  { { QStringLiteral("object"), QStringLiteral("emitter") },
                                    { QStringLiteral("signal"), QStringLiteral("poked") } })
                         .value(QStringLiteral("isError"))
                         .toBool());
    Receiver receiver(QStringLiteral("receiver"));
    QObject::connect(emitter, SIGNAL(poked()), &receiver, SLOT(onPoked()));
    const QJsonObject started = start();
    emitter->poke();
    const QJsonObject stopped = stop(started);
    stop(plain);
    client->callTool(QStringLiteral("signal_unwatch"), { { QStringLiteral("all"), true } });
    const QList<QJsonObject> all = events(started);
    const QList<QJsonObject> runs = deliveries(all);
    ASSERT_EQ(runs.size(), 1) << dump(all);
    EXPECT_EQ(runs.at(0).value(QStringLiteral("object")).toString(), ObjectTree::idFor(&receiver));
    const QJsonObject signalRow =
            content(stopped).value(QStringLiteral("signals")).toArray().at(0).toObject();
    EXPECT_EQ(signalRow.value(QStringLiteral("connected")).toInt(), 1) << dump({ signalRow });
    EXPECT_EQ(signalRow.value(QStringLiteral("unseen")).toInt(), 0) << dump({ signalRow });
}

TEST_F(SlotsTest, ASignalConnectedOnlyToFunctorsSaysHowManyWerentSeen)
{
    // No slot callback comes for a functor: the count comes from Sonde's own connection's
    // (design 0107).
    Receiver receiver(QStringLiteral("receiver"));
    QObject::connect(emitter, &TestObject::poked, &receiver, [] { });
    QObject::connect(emitter, &TestObject::poked, &receiver, [] { });
    const QJsonObject started = start();
    emitter->poke();
    emitter->poke();
    const QJsonObject stopped = stop(started);
    const QJsonObject signalRow =
            content(stopped).value(QStringLiteral("signals")).toArray().at(0).toObject();
    EXPECT_EQ(signalRow.value(QStringLiteral("connected")).toInt(), 2) << dump({ signalRow });
    EXPECT_EQ(signalRow.value(QStringLiteral("unseen")).toInt(), 4) << dump({ signalRow });
    EXPECT_FALSE(signalRow.contains(QStringLiteral("atMost"))) << dump({ signalRow });
}

namespace {

/// @brief Waits until the slot running on @p object's thread, another one, has returned: its
///        delivery is recorded then, not when it did what a test waited for.
void waitForSlotToReturn(QObject *object)
{
    QMetaObject::invokeMethod(object, [] { }, Qt::BlockingQueuedConnection);
}

} // namespace

TEST_F(SlotsTest, AQueuedChainAcrossTwoThreadsIsATreeByCause)
{
    // The design's example: a click saved on an "io" thread, which reports back.
    Worker io(QStringLiteral("io"));
    auto *saver = new Receiver(QStringLiteral("saver"));
    saver->moveToThread(&io);
    Receiver statusBar(QStringLiteral("statusBar"));
    QObject::connect(
            emitter, &TestObject::poked, saver, [saver] { Q_EMIT saver->relayed(); },
            Qt::QueuedConnection);
    QObject::connect(saver, SIGNAL(relayed()), &statusBar, SLOT(onPoked()), Qt::QueuedConnection);

    const QJsonObject started = start();
    emitter->poke();
    ASSERT_TRUE(waitUntil([&] { return statusBar.calls == 1; }));
    waitForSlotToReturn(saver);
    const QJsonObject stopped = stop(started);
    const QList<QJsonObject> all = events(started);

    const QList<QJsonObject> runs = deliveries(all);
    ASSERT_EQ(runs.size(), 2) << dump(all);
    const QJsonObject &toSaver = runs.at(0);
    EXPECT_EQ(toSaver.value(QStringLiteral("thread")).toString(), QStringLiteral("io"));
    EXPECT_EQ(toSaver.value(QStringLiteral("from")).toInteger(), 1);
    const QList<QJsonObject> relayed = emissions(all, QStringLiteral("relayed()"));
    ASSERT_EQ(relayed.size(), 1) << dump(all);
    EXPECT_TRUE(relayed.at(0).value(QStringLiteral("followed")).toBool());
    EXPECT_EQ(relayed.at(0).value(QStringLiteral("in")).toInteger(),
              toSaver.value(QStringLiteral("delivery")).toInteger());
    EXPECT_EQ(relayed.at(0).value(QStringLiteral("thread")).toString(), QStringLiteral("io"));
    const QJsonObject &toStatus = runs.at(1);
    EXPECT_EQ(toStatus.value(QStringLiteral("thread")).toString(), QStringLiteral("main"));
    EXPECT_EQ(toStatus.value(QStringLiteral("from")).toInteger(),
              relayed.at(0).value(QStringLiteral("emission")).toInteger());
    EXPECT_EQ(toStatus.value(QStringLiteral("slot")).toString(), QStringLiteral("onPoked()"));

    // In the summary, each under what caused it, across both threads.
    const QString summary = resultText(stopped);
    const auto at = [&summary](const QString &what) { return summary.indexOf(what); };
    EXPECT_LT(at(QStringLiteral("  #1 ")), at(QStringLiteral("    #2 -> ")))
            << summary.toStdString();
    EXPECT_LT(at(QStringLiteral("    #2 -> ")), at(QStringLiteral("      #3 ")))
            << summary.toStdString();
    EXPECT_LT(at(QStringLiteral("      #3 ")), at(QStringLiteral("        #4 -> ")))
            << summary.toStdString();
    EXPECT_TRUE(summary.contains(QStringLiteral("queued from #3"))) << summary.toStdString();
    // Not deleteLater(): statusBar goes when the test returns, and its destructor calls into
    // saver, its sender, which the io thread would be destroying at the same time.
    io.quit();
    io.wait();
    delete saver;
}

TEST_F(SlotsTest, FollowingStopsAfterThreeHops)
{
    // emitter -> b -> c -> d -> e, each hop queued: three are followed, the fourth counted.
    Receiver b(QStringLiteral("b"));
    Receiver c(QStringLiteral("c"));
    Receiver d(QStringLiteral("d"));
    Receiver e(QStringLiteral("e"));
    QObject::connect(
            emitter, &TestObject::poked, &b, [&b] { Q_EMIT b.relayed(); }, Qt::QueuedConnection);
    QObject::connect(
            &b, &Receiver::relayed, &c, [&c] { Q_EMIT c.relayed(); }, Qt::QueuedConnection);
    QObject::connect(
            &c, &Receiver::relayed, &d, [&d] { Q_EMIT d.relayed(); }, Qt::QueuedConnection);
    QObject::connect(&d, &Receiver::relayed, &e, [&e] { ++e.calls; }, Qt::QueuedConnection);
    const QJsonObject started = start();
    emitter->poke();
    ASSERT_TRUE(waitUntil([&] { return e.calls == 1; }));
    const QJsonObject stopped = stop(started);
    const QList<QJsonObject> all = events(started);
    const QList<QJsonObject> runs = deliveries(all);
    ASSERT_EQ(runs.size(), 3) << dump(all);
    EXPECT_EQ(runs.at(2).value(QStringLiteral("object")).toString(), ObjectTree::idFor(&d));
    EXPECT_EQ(emissions(all, QStringLiteral("relayed()")).size(), 3) << dump(all);
    EXPECT_GE(content(stopped).value(QStringLiteral("notRecorded")).toInt(), 1);
}

TEST_F(SlotsTest, AConnectionMadeDuringTheTraceMarksItsSignalsTies)
{
    Receiver receiver(QStringLiteral("receiver"));
    QObject::connect(
            emitter, &TestObject::poked, &receiver, [&receiver] { ++receiver.calls; },
            Qt::QueuedConnection);
    const QJsonObject started = start();
    emitter->poke();
    QObject::connect(emitter, &TestObject::poked, &receiver, [] { }, Qt::QueuedConnection);
    emitter->poke();
    stop(started);
    const QList<QJsonObject> runs = deliveries(events(started));
    ASSERT_EQ(runs.size(), 3) << dump(runs);
    for (const QJsonObject &run : runs) {
        EXPECT_EQ(run.value(QStringLiteral("uncertain")).toString(),
                  QStringLiteral("connections changed"))
                << dump(runs);
    }
}

TEST_F(SlotsTest, ASignalEmittedFromTwoThreadsMarksItsTies)
{
    Receiver receiver(QStringLiteral("receiver"));
    QObject::connect(
            emitter, &TestObject::poked, &receiver, [&receiver] { ++receiver.calls; },
            Qt::QueuedConnection);
    const QJsonObject started = start();
    emitter->poke();
    std::thread other([this] { Q_EMIT emitter->poked(); });
    other.join();
    ASSERT_TRUE(waitUntil([&] { return receiver.calls == 2; }));
    stop(started);
    const QList<QJsonObject> runs = deliveries(events(started));
    ASSERT_EQ(runs.size(), 2) << dump(runs);
    EXPECT_EQ(runs.at(1).value(QStringLiteral("uncertain")).toString(),
              QStringLiteral("emitted from 2 threads"))
            << dump(runs);
}

TEST_F(SlotsTest, ADeliveryWaitingAsTheTraceStartsIsTheBlindSpot)
{
    // The receiver's thread is busy as the trace starts, with a delivery from before it
    // waiting: as section 4 documents, the first delivery is tied to the first emission
    // of the trace, wrongly and unmarked; the second is past the emissions, so it is
    // "emitted before the trace".
    Worker busy(QStringLiteral("busy"));
    auto *receiver = new Receiver(QStringLiteral("receiver"));
    receiver->moveToThread(&busy);
    std::atomic<int> calls{ 0 };
    QObject::connect(
            emitter, &TestObject::poked, receiver, [&calls] { ++calls; }, Qt::QueuedConnection);
    QSemaphore hold;
    QMetaObject::invokeMethod(receiver, [&hold] { hold.acquire(); }, Qt::QueuedConnection);
    emitter->poke(); // waits behind the hold
    const QJsonObject started = start();
    emitter->poke();
    hold.release();
    ASSERT_TRUE(waitUntil([&] { return calls.load() == 2; }));
    waitForSlotToReturn(receiver);
    stop(started);
    const QList<QJsonObject> runs = deliveries(events(started));
    ASSERT_EQ(runs.size(), 2) << dump(runs);
    EXPECT_EQ(runs.at(0).value(QStringLiteral("from")).toInteger(), 1);
    EXPECT_FALSE(runs.at(0).contains(QStringLiteral("uncertain")));
    EXPECT_TRUE(runs.at(1).value(QStringLiteral("from")).isNull()) << dump(runs);
    EXPECT_EQ(runs.at(1).value(QStringLiteral("note")).toString(),
              QStringLiteral("emitted before the trace"));
    QMetaObject::invokeMethod(receiver, &QObject::deleteLater);
}

TEST_F(SlotsTest, AReceiverDestroyedWithDeliveriesWaitingShiftsNoTieButIsAChange)
{
    const Receiver *const gone = new Receiver(QStringLiteral("gone"));
    Receiver kept(QStringLiteral("kept"));
    QObject::connect(emitter, &TestObject::poked, gone, [] { }, Qt::QueuedConnection);
    QObject::connect(
            emitter, &TestObject::poked, &kept, [&kept] { ++kept.calls; }, Qt::QueuedConnection);
    const QJsonObject started = start();
    emitter->poke();
    delete gone; // its waiting delivery goes with it
    emitter->poke();
    stop(started);
    const QList<QJsonObject> runs = deliveries(events(started));
    ASSERT_EQ(runs.size(), 2) << dump(runs);
    const QList<QJsonObject> poked = emissions(events(started), QStringLiteral("poked()"));
    ASSERT_EQ(poked.size(), 2);
    // Its whole connection went, so no tie shifts (section 4's last row); but the count of
    // connections changed, which marks the later ties (its second row).
    EXPECT_EQ(runs.at(0).value(QStringLiteral("from")),
              poked.at(0).value(QStringLiteral("emission")));
    EXPECT_EQ(runs.at(1).value(QStringLiteral("from")),
              poked.at(1).value(QStringLiteral("emission")));
    EXPECT_EQ(runs.at(1).value(QStringLiteral("uncertain")).toString(),
              QStringLiteral("connections changed"))
            << dump(runs);
}

namespace {

/// @brief What happens to a receiver that calls deleteLater() from a queued slot, with
///        and without a nested event loop, as a list of steps (design 0103, section 12).
QStringList deleteLaterSteps(TestObject *emitter)
{
    QStringList steps;
    for (const bool nested : { false, true }) {
        auto *receiver = new Receiver(QStringLiteral("doomed"));
        bool destroyed = false;
        QObject::connect(receiver, &QObject::destroyed, [&steps, &destroyed] {
            steps << "destroyed";
            destroyed = true;
        });
        const QMetaObject::Connection c = QObject::connect(
                emitter, &TestObject::poked, receiver,
                [receiver, nested, &steps] {
                    steps << "slot begins";
                    receiver->deleteLater();
                    if (nested) {
                        QEventLoop loop;
                        QTimer::singleShot(0, &loop, &QEventLoop::quit);
                        loop.exec();
                        steps << "nested loop ended";
                    }
                    steps << "slot ends";
                },
                Qt::QueuedConnection);
        emitter->poke();
        steps << "emitted";
        // Until the deferred delete has run, not for a fixed time: on a slow machine it can
        // come after any fixed wait, and then steps (which is the caller's list, returned in
        // place) would gain "destroyed" from whatever next runs the loop.
        if (!waitUntil([&destroyed] { return destroyed; }))
            steps << "never destroyed";
        steps << "after the loop";
        QObject::disconnect(c);
    }
    return steps;
}

} // namespace

TEST_F(SlotsTest, DeliveringItselfChangesNothingTheApplicationSees)
{
    const QStringList without = deleteLaterSteps(emitter);
    const QJsonObject started = start();
    const QStringList with = deleteLaterSteps(emitter);
    stop(started);
    EXPECT_EQ(with, without);
    EXPECT_EQ(deliveries(events(started)).size(), 2) << dump(deliveries(events(started)));

    // An event filter on the receiver, and one on the application (as notify() sees it),
    // see each call once.
    Receiver receiver(QStringLiteral("filtered"));
    MetaCallCounter onReceiver;
    MetaCallCounter onApplication;
    receiver.installEventFilter(&onReceiver);
    QCoreApplication::instance()->installEventFilter(&onApplication);
    QObject::connect(emitter, SIGNAL(poked()), &receiver, SLOT(onPoked()), Qt::QueuedConnection);
    const QJsonObject again = start();
    emitter->poke();
    stop(again);
    QCoreApplication::instance()->removeEventFilter(&onApplication);
    EXPECT_EQ(receiver.calls, 1);
    EXPECT_EQ(onReceiver.seen, 1);
    EXPECT_GE(onApplication.seen, 1);
    EXPECT_EQ(deliveries(events(again)).size(), 1);
}

TEST_F(SlotsTest, AWrongLayoutLeavesQueuedSlotsOutSafely)
{
    SlotRecording::forceLayoutProblemForTest(QStringLiteral("a test says so"));
    Receiver direct(QStringLiteral("direct"));
    Receiver queued(QStringLiteral("queued"));
    QObject::connect(emitter, SIGNAL(poked()), &direct, SLOT(onPoked()));
    QObject::connect(emitter, SIGNAL(poked()), &queued, SLOT(onPoked()), Qt::QueuedConnection);
    const QJsonObject started = start();
    emitter->poke();
    stop(started);
    SlotRecording::forceLayoutProblemForTest({ });
    EXPECT_TRUE(resultText(started).contains(
            QStringLiteral("Queued deliveries aren't recorded: a test says so")))
            << resultText(started).toStdString();
    EXPECT_EQ(queued.calls, 1);
    const QList<QJsonObject> runs = deliveries(events(started));
    ASSERT_EQ(runs.size(), 1) << dump(runs);
    EXPECT_EQ(runs.at(0).value(QStringLiteral("connection")).toString(), QStringLiteral("direct"));
}

namespace {

/// @brief A QEvent::MetaCall event of a class of its own, as QtDBus's are, laid out as a
///        queued call from @p from's signal @p signal: Sonde must let it through unread.
class ForeignCall : public Detail::MetaCallEventLayout
{
public:
    /// @brief An event as if from @p from's signal @p signal.
    ForeignCall(const QObject *from, int signal)
    {
        t = QEvent::MetaCall;
        signalId = signal;
        sender = from;
    }
};

/// @brief Takes the MetaCall events that reach it, counting them, without calling anything:
///        QObject::event() would call a queued call's slot.
class MetaCallSink : public QObject
{
public:
    int seen = 0; ///< MetaCall events that reached event().
    /// @brief Counts MetaCall events, and takes them.
    bool event(QEvent *event) override
    {
        if (event->type() == QEvent::MetaCall) {
            ++seen;
            return true;
        }
        return QObject::event(event);
    }
};

/// @brief Reads the signal index of the queued calls that reach its object.
class SignalIdReader : public QObject
{
public:
    int signalId = -1; ///< The last call's, as the signal-spy callbacks give it.
    /// @brief Reads it.
    bool eventFilter(QObject * /*watched*/, QEvent *event) override
    {
        if (event->type() == QEvent::MetaCall)
            signalId = Detail::readMetaCall(event).signalId;
        return false;
    }
};

} // namespace

TEST_F(SlotsTest, AMetaCallEventOfAnotherClassIsLetThroughUnread)
{
    // poked()'s index, from a real queued call.
    Receiver receiver(QStringLiteral("queued"));
    SignalIdReader reader;
    receiver.installEventFilter(&reader);
    QObject::connect(emitter, SIGNAL(poked()), &receiver, SLOT(onPoked()), Qt::QueuedConnection);
    emitter->poke();
    spin(30);
    ASSERT_GE(reader.signalId, 0);

    // The same sender and signal in an event of another class: read as a queued call, it
    // would be recorded as a delivery of poked().
    MetaCallSink sink;
    const QJsonObject started = start();
    QCoreApplication::postEvent(&sink, new ForeignCall(emitter, reader.signalId));
    spin(30);
    stop(started);
    EXPECT_EQ(sink.seen, 1);
    EXPECT_TRUE(deliveries(events(started)).isEmpty()) << dump(deliveries(events(started)));
}

TEST_F(SlotsTest, ABlockingQueuedDeliveryIsRecorded)
{
    // From Qt 6.11 a blocking call is a QMetaCallEvent, and other queued calls, which the
    // layout check sees, are QQueuedMetaCallEvents: the lookup finds the first.
    Worker io(QStringLiteral("io"));
    auto *saver = new Receiver(QStringLiteral("saver"));
    saver->moveToThread(&io);
    Receiver statusBar(QStringLiteral("statusBar"));
    QObject::connect(
            emitter, &TestObject::poked, saver, [saver] { Q_EMIT saver->relayed(); },
            Qt::QueuedConnection);
    QObject::connect(saver, SIGNAL(relayed()), &statusBar, SLOT(onPoked()),
                     Qt::BlockingQueuedConnection);

    const QJsonObject started = start();
    emitter->poke();
    ASSERT_TRUE(waitUntil([&] { return statusBar.calls == 1; }));
    waitForSlotToReturn(saver);
    stop(started);
    const QList<QJsonObject> runs = deliveries(events(started));
    ASSERT_EQ(runs.size(), 2) << dump(runs);
    EXPECT_EQ(runs.at(1).value(QStringLiteral("connection")).toString(), QStringLiteral("blocking"))
            << dump(runs);
    EXPECT_EQ(runs.at(1).value(QStringLiteral("slot")).toString(), QStringLiteral("onPoked()"));
    io.quit();
    io.wait();
    delete saver;
}

#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
// Design 0113. Only macOS and Windows name this program's functions.
TEST_F(SlotsTest, AQueuedMemberFunctionIsNamed)
{
    // NOLINTNEXTLINE(misc-const-correctness): its slots count
    Receiver receiver(QStringLiteral("receiver"));
    QObject::connect(emitter, &TestObject::poked, &receiver, &Receiver::onPoked,
                     Qt::QueuedConnection);
    QObject::connect(emitter, &TestObject::poked, &receiver, &Receiver::onPokedVirtually,
                     Qt::QueuedConnection);
    const QJsonObject started = start();
    emitter->poke();
    stop(started);
    EXPECT_EQ(receiver.calls, 3);
    const QList<QJsonObject> runs = deliveries(events(started));
    ASSERT_EQ(runs.size(), 2) << dump(runs);
    const QString named = runs.at(0).value(QStringLiteral("function")).toString();
    EXPECT_TRUE(named.contains(QStringLiteral("Receiver::onPoked"))) << named.toStdString();
    const QString virtualOne = runs.at(1).value(QStringLiteral("function")).toString();
    EXPECT_TRUE(virtualOne.startsWith(QStringLiteral("a virtual member function of ")))
            << virtualOne.toStdString();
    EXPECT_TRUE(virtualOne.endsWith(QStringLiteral("Receiver"))) << virtualOne.toStdString();
}

TEST_F(SlotsTest, AMemberFunctionPointerNotReadBackLeavesItsClass)
{
    SlotRecording::forceMemberSlotProblemForTest(true);
    const auto restore = qScopeGuard([] { SlotRecording::forceMemberSlotProblemForTest(false); });
    // NOLINTNEXTLINE(misc-const-correctness): its slots count
    Receiver receiver(QStringLiteral("receiver"));
    QObject::connect(emitter, &TestObject::poked, &receiver, &Receiver::onPoked,
                     Qt::QueuedConnection);
    const QJsonObject started = start();
    emitter->poke();
    stop(started);
    EXPECT_EQ(receiver.calls, 1);
    const QList<QJsonObject> runs = deliveries(events(started));
    ASSERT_EQ(runs.size(), 1) << dump(runs);
    const QString named = runs.at(0).value(QStringLiteral("function")).toString();
    EXPECT_TRUE(named.startsWith(QStringLiteral("a member function of "))) << named.toStdString();
    EXPECT_TRUE(named.endsWith(QStringLiteral("Receiver"))) << named.toStdString();
}
#endif

TEST_F(SlotsTest, CountingConnectionsFromTheBeginCallbackDoesntDeadlock)
{
    // The spike of section 8, kept: a worker emits the traced signal while others connect
    // and disconnect, and the main thread emits too.
    Receiver receiver(QStringLiteral("receiver"));
    QObject::connect(emitter, SIGNAL(poked()), &receiver, SLOT(onPoked()));
    const QJsonObject started =
            start(QStringLiteral("emitter"), { { QStringLiteral("durationMs"), 60000 } });
    std::atomic<bool> done{ false };
    std::thread emitting([&] {
        while (!done.load())
            Q_EMIT emitter->poked();
    });
    // Connecting to another of the emitter's signals takes the same lock as receivers() in
    // the begin callback (Qt's connection locks are shared by sender), which is what could
    // deadlock. Not poked(): an emission calling a functor that another thread has just
    // connected reads the slot object before anything orders its construction, since Qt
    // publishes a connection with a relaxed store (TSan reports it in
    // QSlotObjectBase::call(), directly, and in queued_activate(), queued from two threads).
    const QObject context;
    std::thread connecting([&] {
        while (!done.load()) {
            const auto c = QObject::connect(emitter, &TestObject::nudged, &context, [] { });
            QObject::disconnect(c);
        }
    });
    for (int i = 0; i < 200; ++i)
        emitter->poke();
    done = true;
    emitting.join();
    connecting.join();
    stop(started);
    EXPECT_GE(receiver.calls, 200);
}

TEST_F(SlotsTest, AWatchWithSlotsEndsWithItsServer)
{
    // The 1.17.0 review: a watch with `slots` left Qt's hooks installed after its server was
    // destroyed, and every emission in the process went through them.
    const QString otherName = uniqueName(QStringLiteral("slots-other"));
    auto other = std::make_unique<Server>();
    installIntrospectionTools(*other);
    ASSERT_TRUE(other->listenLocal(otherName));
    {
        LocalClient otherClient(otherName);
        otherClient.initialize();
        const QJsonObject watch =
                otherClient.callTool(QStringLiteral("signal_watch"),
                                     { { QStringLiteral("object"), QStringLiteral("emitter") },
                                       { QStringLiteral("signal"), QStringLiteral("poked") },
                                       { QStringLiteral("slots"), true } });
        ASSERT_FALSE(watch.value(QStringLiteral("isError")).toBool())
                << resultText(watch).toStdString();
        const Detail::SignalSpyCallbacks *set = Detail::signalSpyCallbackSet()->load();
        ASSERT_TRUE(set && set->signalBegin); // recording
    }
    other.reset();
    const Detail::SignalSpyCallbacks *set = Detail::signalSpyCallbackSet()->load();
    EXPECT_TRUE(!set || (!set->signalBegin && !set->signalEnd && !set->slotBegin));
}

TEST_F(SlotsTest, AWatchOnAWorkersObjectRecordsItsSlotsAndFollows)
{
    Worker thread(QStringLiteral("worker"));
    auto *worker = new WorkerObject(QStringLiteral("counter"));
    worker->moveToThread(&thread);
    Receiver display(QStringLiteral("display"));
    Receiver echo(QStringLiteral("echo"));
    QObject::connect(
            worker, &WorkerObject::counted, &display,
            [&display](int) {
                ++display.calls;
                Q_EMIT display.relayed();
            },
            Qt::QueuedConnection);
    QObject::connect(&display, SIGNAL(relayed()), &echo, SLOT(onPoked()));
    // Found through a roots provider, as worker objects are (design 0059).
    const QPointer<QObject> exposed(worker);
    ObjectTree::addRootsProvider(QStringLiteral("test-slots"), [exposed] {
        return exposed ? QObjectList{ exposed.data() } : QObjectList{ };
    });
    const auto unregister =
            qScopeGuard([] { ObjectTree::addRootsProvider(QStringLiteral("test-slots"), { }); });
    const QJsonObject watch =
            client->callTool(QStringLiteral("signal_watch"),
                             { { QStringLiteral("object"), ObjectTree::idFor(worker) },
                               { QStringLiteral("signal"), QStringLiteral("counted") },
                               { QStringLiteral("slots"), true } });
    if (watch.value(QStringLiteral("isError")).toBool())
        GTEST_SKIP() << resultText(watch).toStdString();
    QMetaObject::invokeMethod(worker, [worker] { worker->bump(1); }, Qt::QueuedConnection);
    ASSERT_TRUE(waitUntil([&] { return echo.calls == 1; }));
    spin(30);
    const QList<QJsonObject> runs = deliveries(events(watch, QStringLiteral("delivery")));
    ASSERT_EQ(runs.size(), 2) << dump(runs);
    EXPECT_EQ(runs.at(0).value(QStringLiteral("watch")).toInt(),
              content(watch).value(QStringLiteral("watch")).toInt());
    EXPECT_EQ(runs.at(0).value(QStringLiteral("connection")).toString(), QStringLiteral("queued"));
    EXPECT_EQ(runs.at(0).value(QStringLiteral("from")).toInteger(), 1);
    EXPECT_EQ(runs.at(0).value(QStringLiteral("thread")).toString(), QStringLiteral("main"));
    EXPECT_EQ(runs.at(1).value(QStringLiteral("connection")).toString(), QStringLiteral("direct"));
    EXPECT_EQ(runs.at(1).value(QStringLiteral("slot")).toString(), QStringLiteral("onPoked()"));
    const QList<QJsonObject> counted = events(watch, QStringLiteral("counted"));
    ASSERT_EQ(counted.size(), 1) << dump(counted);
    EXPECT_EQ(counted.at(0).value(QStringLiteral("emission")).toInteger(), 1);
    EXPECT_EQ(events(watch, QStringLiteral("relayed")).size(), 1);

    // The watched object destroyed: its entry goes, and the watch ends.
    QMetaObject::invokeMethod(worker, &QObject::deleteLater);
    ASSERT_TRUE(waitUntil([&] { return !events(watch, QStringLiteral("destroyed")).isEmpty(); }));
    // destroyed() comes at the start of its destructor: let it end before display goes,
    // whose destructor calls into worker, its sender.
    thread.quit();
    thread.wait();
}

TEST_F(SlotsTest, AFollowedObjectsAddressReusedStartsAfresh)
{
    // A followed object destroyed, and another made at its address: the new one isn't
    // followed, so its queued call isn't tied to the old one's emissions (section 5).
    alignas(Receiver) std::array<unsigned char, sizeof(Receiver)> storage{ };
    auto *first = new (storage.data()) Receiver(QStringLiteral("first"));
    Receiver last(QStringLiteral("last"));
    QObject::connect(
            emitter, &TestObject::poked, first, [first] { Q_EMIT first->relayed(); },
            Qt::QueuedConnection);
    QObject::connect(first, SIGNAL(relayed()), &last, SLOT(onPoked()), Qt::QueuedConnection);
    const QJsonObject started = start();
    emitter->poke();
    ASSERT_TRUE(waitUntil([&] { return last.calls == 1; }));
    first->~Receiver();
    auto *second = new (storage.data()) Receiver(QStringLiteral("second"));
    ASSERT_EQ(static_cast<void *>(second), static_cast<void *>(storage.data()));
    QObject::connect(second, SIGNAL(relayed()), &last, SLOT(onPoked()), Qt::QueuedConnection);
    Q_EMIT second->relayed();
    ASSERT_TRUE(waitUntil([&] { return last.calls == 2; }));
    const QJsonObject stopped = stop(started);
    second->~Receiver();
    const QList<QJsonObject> all = events(started);
    const QList<QJsonObject> runs = deliveries(all);
    ASSERT_EQ(runs.size(), 2) << dump(all);
    EXPECT_EQ(emissions(all, QStringLiteral("relayed()")).size(), 1) << dump(all);
    // The second object's emission and its delivery weren't counted against the first's.
    EXPECT_EQ(content(stopped).value(QStringLiteral("notRecorded")).toInt(), 0)
            << resultText(stopped).toStdString();
    for (const auto &row : content(stopped).value(QStringLiteral("signals")).toArray()) {
        EXPECT_EQ(row.toObject().value(QStringLiteral("unseen")).toInt(), 0)
                << resultText(stopped).toStdString();
    }
}

#include "test_slots.moc"

// --- Naming what wasn't seen (design 0126) ---------------------------------------------------

TEST_F(SlotsTest, AStoppedTraceNamesTheConnectionsItDidntSee)
{
    Receiver receiver(QStringLiteral("receiver"));
    QObject::connect(emitter, SIGNAL(poked()), &receiver, SLOT(onPoked())); // seen
    QObject::connect(emitter, &TestObject::poked, &receiver, [] { }); // not seen
    QObject::connect(emitter, &TestObject::poked, &receiver, &Receiver::onPokedVirtually);
    const QJsonObject started = start();
    emitter->poke();
    const QJsonObject stopped = stop(started);
    const QString text = resultText(stopped);
    const QString id = ObjectTree::idFor(&receiver);
    EXPECT_TRUE(
            text.contains(QStringLiteral("Not seen, of the connections there at the end:\n"
                                         "  %1 SondeTest::TestObject#emitter poked(), 2 not seen:\n"
                                         "    -> %2 Receiver#receiver  ")
                                  .arg(ObjectTree::idFor(emitter), id)))
            << text.toStdString();
    EXPECT_EQ(text.count(QStringLiteral("    -> ")), 2) << text.toStdString();
    EXPECT_FALSE(text.contains(QStringLiteral("onPoked()  auto"))) << text.toStdString();

    QJsonArray unseen;
    for (const auto &row : content(stopped).value(QStringLiteral("signals")).toArray()) {
        if (row.toObject().value(QStringLiteral("signal")) == QStringLiteral("poked()"))
            unseen = row.toObject().value(QStringLiteral("unseenConnections")).toArray();
    }
    ASSERT_EQ(unseen.size(), 2) << QJsonDocument(content(stopped)).toJson().toStdString();
    EXPECT_EQ(unseen.at(0).toObject().value(QStringLiteral("receiver")), id);
    EXPECT_EQ(unseen.at(0).toObject().value(QStringLiteral("type")), QStringLiteral("auto"));
}

TEST_F(SlotsTest, ATraceThatSawEveryDeliveryNamesNothing)
{
    Receiver receiver(QStringLiteral("receiver"));
    QObject::connect(emitter, SIGNAL(poked()), &receiver, SLOT(onPoked()));
    const QJsonObject started = start();
    emitter->poke();
    EXPECT_FALSE(resultText(stop(started)).contains(QStringLiteral("Not seen")));
}

TEST_F(SlotsTest, ASignalWithManyUnseenConnectionsNamesFive)
{
    Receiver receiver(QStringLiteral("receiver"));
    for (int i = 0; i < 7; ++i)
        QObject::connect(emitter, &TestObject::poked, &receiver, [] { });
    const QJsonObject started = start();
    emitter->poke();
    const QJsonObject stopped = stop(started);
    const QString text = resultText(stopped);
    EXPECT_EQ(text.count(QStringLiteral("    -> ")), 5) << text.toStdString();
    EXPECT_TRUE(text.contains(
            QStringLiteral("    and 2 more; object_inspect with connections lists them all")))
            << text.toStdString();
}

TEST_F(SlotsTest, AnUnwatchNamesTheConnectionsTheWatchDidntSee)
{
    Receiver receiver(QStringLiteral("receiver"));
    QObject::connect(emitter, &TestObject::poked, &receiver, [] { });
    const QJsonObject watch =
            client->callTool(QStringLiteral("signal_watch"),
                             { { QStringLiteral("object"), QStringLiteral("emitter") },
                               { QStringLiteral("signal"), QStringLiteral("poked") },
                               { QStringLiteral("slots"), true } });
    ASSERT_FALSE(watch.value(QStringLiteral("isError")).toBool())
            << resultText(watch).toStdString();
    emitter->poke();
    spin(30);
    const QString text = resultText(client->callTool(
            QStringLiteral("signal_unwatch"),
            { { QStringLiteral("watch"), content(watch).value(QStringLiteral("watch")) } }));
    EXPECT_TRUE(
            text.contains(QStringLiteral("1 not seen over 1 emission(s))\n"
                                         "Not seen, of the connections there at the end:\n"
                                         "  %1 poked(), 1 not seen:\n    -> %2 Receiver#receiver")
                                  .arg(ObjectTree::idFor(emitter), ObjectTree::idFor(&receiver))))
            << text.toStdString();
}

TEST_F(SlotsTest, AnUnwatchOfAWorkersObjectReadsItsConnectionsOnItsThread)
{
    Worker thread(QStringLiteral("worker"));
    auto *worker = new WorkerObject(QStringLiteral("counter"));
    worker->moveToThread(&thread);
    // A direct connection with the worker as context: on its thread, not seen.
    QObject::connect(worker, &WorkerObject::counted, worker, [](int) { }, Qt::DirectConnection);
    const QPointer<QObject> exposed(worker);
    ObjectTree::addRootsProvider(QStringLiteral("test-slots"), [exposed] {
        return exposed ? QObjectList{ exposed.data() } : QObjectList{ };
    });
    const auto unregister =
            qScopeGuard([] { ObjectTree::addRootsProvider(QStringLiteral("test-slots"), { }); });
    const QJsonObject watch =
            client->callTool(QStringLiteral("signal_watch"),
                             { { QStringLiteral("object"), ObjectTree::idFor(worker) },
                               { QStringLiteral("signal"), QStringLiteral("counted") },
                               { QStringLiteral("slots"), true } });
    if (watch.value(QStringLiteral("isError")).toBool())
        GTEST_SKIP() << resultText(watch).toStdString();
    QMetaObject::invokeMethod(worker, [worker] { worker->bump(1); }, Qt::QueuedConnection);
    ASSERT_TRUE(waitUntil([&] { return !events(watch, QStringLiteral("counted")).isEmpty(); }));
    const QString text = resultText(client->callTool(
            QStringLiteral("signal_unwatch"),
            { { QStringLiteral("watch"), content(watch).value(QStringLiteral("watch")) } }));
    EXPECT_TRUE(text.contains(QStringLiteral("    -> %1 SondeTest::WorkerObject#counter  ")
                                      .arg(ObjectTree::idFor(worker))))
            << text.toStdString();
    QMetaObject::invokeMethod(worker, &QObject::deleteLater);
    thread.quit();
    thread.wait();
}

TEST_F(SlotsTest, AnUnwatchWhoseThreadIsBusySaysItsThreadDidntAnswer)
{
    using namespace std::chrono_literals;
    ServerLimits limits;
    limits.guiResponseTimeout = 200ms;
    server.setLimits(limits);
    Worker thread(QStringLiteral("worker"));
    auto *worker = new WorkerObject(QStringLiteral("busy"));
    worker->moveToThread(&thread);
    QObject::connect(worker, &WorkerObject::counted, worker, [](int) { }, Qt::DirectConnection);
    const QPointer<QObject> exposed(worker);
    ObjectTree::addRootsProvider(QStringLiteral("test-slots"), [exposed] {
        return exposed ? QObjectList{ exposed.data() } : QObjectList{ };
    });
    const auto unregister =
            qScopeGuard([] { ObjectTree::addRootsProvider(QStringLiteral("test-slots"), { }); });
    const QJsonObject watch =
            client->callTool(QStringLiteral("signal_watch"),
                             { { QStringLiteral("object"), ObjectTree::idFor(worker) },
                               { QStringLiteral("signal"), QStringLiteral("counted") },
                               { QStringLiteral("slots"), true } });
    if (watch.value(QStringLiteral("isError")).toBool())
        GTEST_SKIP() << resultText(watch).toStdString();
    QMetaObject::invokeMethod(worker, [worker] { worker->bump(1); }, Qt::QueuedConnection);
    ASSERT_TRUE(waitUntil([&] { return !events(watch, QStringLiteral("counted")).isEmpty(); }));
    // The worker's thread busy until the unwatch has answered.
    QSemaphore busy;
    QSemaphore release;
    QMetaObject::invokeMethod(
            worker,
            [&busy, &release] {
                busy.release();
                release.acquire();
            },
            Qt::QueuedConnection);
    busy.acquire();
    const QString text = resultText(client->callTool(
            QStringLiteral("signal_unwatch"),
            { { QStringLiteral("watch"), content(watch).value(QStringLiteral("watch")) } }));
    release.release();
    EXPECT_TRUE(text.contains(QStringLiteral(
            "counted(int), 1 not seen: not named, its thread didn't answer in time")))
            << text.toStdString();
    QMetaObject::invokeMethod(worker, &QObject::deleteLater);
    thread.quit();
    thread.wait();
}

TEST_F(SlotsTest, AMainThreadReceiverCalledOnAWorkerIsNamedFromItsCopy)
{
    // The slot runs on the worker, which may not read the receiver's name (design 0119): it
    // asks the main thread for a copy, so the first delivery is unnamed and later ones aren't.
    Worker thread(QStringLiteral("worker"));
    auto *worker = new WorkerObject(QStringLiteral("counter"));
    worker->moveToThread(&thread);
    Receiver display(QStringLiteral("display"));
    QObject::connect(worker, SIGNAL(counted(int)), &display, SLOT(onPoked()), Qt::DirectConnection);
    const QPointer<QObject> exposed(worker);
    ObjectTree::addRootsProvider(QStringLiteral("test-slots"), [exposed] {
        return exposed ? QObjectList{ exposed.data() } : QObjectList{ };
    });
    const auto unregister =
            qScopeGuard([] { ObjectTree::addRootsProvider(QStringLiteral("test-slots"), { }); });
    const QJsonObject watch =
            client->callTool(QStringLiteral("signal_watch"),
                             { { QStringLiteral("object"), ObjectTree::idFor(worker) },
                               { QStringLiteral("signal"), QStringLiteral("counted") },
                               { QStringLiteral("slots"), true } });
    if (watch.value(QStringLiteral("isError")).toBool())
        GTEST_SKIP() << resultText(watch).toStdString();
    const auto texts = [&] {
        const QJsonObject r = client->callTool(
                QStringLiteral("event_read"),
                { { QStringLiteral("sources"), QJsonArray{ QStringLiteral("signals") } },
                  { QStringLiteral("sinceSequence"),
                    content(watch).value(QStringLiteral("lastSequence")) } });
        QStringList found;
        for (const auto &e : content(r).value(QStringLiteral("events")).toArray()) {
            if (e.toObject().value(QStringLiteral("category")) == QStringLiteral("delivery"))
                found << e.toObject().value(QStringLiteral("message")).toString();
        }
        return found;
    };
    for (int i = 1; i <= 2; ++i) {
        QMetaObject::invokeMethod(worker, [worker, i] { worker->bump(i); }, Qt::QueuedConnection);
        ASSERT_TRUE(waitUntil([&] { return texts().size() == i; }))
                << texts().join(u'\n').toStdString();
    }
    const QStringList delivered = texts();
    const QString named =
            ObjectTree::idFor(&display) + QStringLiteral(" Receiver#display onPoked()");
    EXPECT_FALSE(delivered.at(0).contains(named)) << delivered.at(0).toStdString();
    EXPECT_TRUE(delivered.at(1).contains(named)) << delivered.at(1).toStdString();
    QMetaObject::invokeMethod(worker, &QObject::deleteLater);
    thread.quit();
    thread.wait();
}
