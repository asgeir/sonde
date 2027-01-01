// signal_watch / signal_unwatch.

#include <sonde/eventsource.h>
#include <sonde/introspectiontools.h>
#include <sonde/server.h>

#include "connections_p.h"
#include "signalspy_p.h"
#include "testobject.h"
#include "testsupport.h"

#include <QtCore/QJsonDocument>
#include <QtCore/QMetaMethod>
#include <QtCore/QPointer>
#include <QtCore/QRegularExpression>
#include <QtCore/QThread>
#include <QtCore/QTimer>

#include <atomic>
#include <thread>

#include <sonde/objecttree.h>

#include <gtest/gtest.h>

using namespace Sonde;
using namespace SondeTest;

namespace {

/// @brief Fixture with the introspection (and so the signal) tools and a TestObject under the application.
class SignalTest : public ::testing::Test
{
protected:
    /// @brief Installs the tools, creates the object, connects a client.
    void SetUp() override
    {
        name = uniqueName(QStringLiteral("signals"));
        installIntrospectionTools(server);
        ASSERT_TRUE(server.listenLocal(name));
        object = new TestObject(QCoreApplication::instance(), QStringLiteral("emitter"));
        client = std::make_unique<LocalClient>(name);
        client->initialize();
    }

    /// @brief Deletes the object.
    void TearDown() override { delete object; }

    /// @brief Calls a tool and returns the whole result.
    QJsonObject call(const QString &tool, const QJsonObject &args)
    {
        return client->callTool(tool, args);
    }
    /// @brief Calls a tool and returns its text.
    QString text(const QString &tool, const QJsonObject &args)
    {
        return client->callToolText(tool, args);
    }
    /// @brief Calls a tool and reports whether it failed.
    bool fails(const QString &tool, const QJsonObject &args)
    {
        return call(tool, args).value(QStringLiteral("isError")).toBool();
    }

    /// @brief Starts a watch and returns its structured result.
    QJsonObject watch(const QString &spec, const QString &signal)
    {
        return call(QStringLiteral("signal_watch"),
                    { { QStringLiteral("object"), spec }, { QStringLiteral("signal"), signal } })
                .value(QStringLiteral("structuredContent"))
                .toObject();
    }

    /// @brief The "signals" events after @p since, as text.
    QString eventsSince(const QJsonObject &watchResult)
    {
        spin(20); // events from other threads would be queued; these aren't, but be safe
        return text(QStringLiteral("event_read"),
                    { { QStringLiteral("sources"), QJsonArray{ QStringLiteral("signals") } },
                      { QStringLiteral("sinceSequence"),
                        watchResult.value(QStringLiteral("lastSequence")) } });
    }

    Server server; ///< Server under test.
    QString name; ///< Local socket name.
    TestObject *object = nullptr; ///< "emitter", child of the application.
    std::unique_ptr<LocalClient> client; ///< Initialized client.
};

} // namespace

TEST_F(SignalTest, ToolsAndSourceAreInstalled)
{
    EXPECT_TRUE(server.hasTool(QStringLiteral("signal_watch")));
    EXPECT_TRUE(server.hasTool(QStringLiteral("signal_unwatch")));
    bool found = false;
    for (const EventSource *s : server.eventSources())
        found = found || s->name() == QLatin1StringView("signals");
    EXPECT_TRUE(found);
}

TEST_F(SignalTest, EmissionsBecomeEventsWithArguments)
{
    const QJsonObject w = watch(QStringLiteral("emitter"), QStringLiteral("objectNameChanged"));
    ASSERT_TRUE(w.contains(QStringLiteral("watch")));
    EXPECT_EQ(w.value(QStringLiteral("signals")).toArray(),
              QJsonArray{ QStringLiteral("objectNameChanged(QString)") });
    object->setObjectName(QStringLiteral("renamed"));
    const QString t = eventsSince(w);
    EXPECT_TRUE(t.contains(QStringLiteral("objectNameChanged(\"renamed\")"))) << t.toStdString();
    EXPECT_TRUE(t.contains(ObjectTree::idFor(object))) << t.toStdString();
}

TEST_F(SignalTest, AWatchedSignalEmittedWhileAnEventGoesOutIsLeftOut)
{
    // Something that reacts to a "signals" event on the same thread (a ui_open window
    // showing it, say) emits another watched signal: that emission is left out, rather
    // than handled inside the first, which holds the source's lock while it emits.
    watch(QStringLiteral("emitter"), QStringLiteral("poked"));
    const QJsonObject w = watch(QStringLiteral("emitter"), QStringLiteral("nudged"));
    EventSource *signalsSource = nullptr;
    for (EventSource *s : server.eventSources()) {
        if (s->name() == QLatin1StringView("signals"))
            signalsSource = s;
    }
    ASSERT_NE(signalsSource, nullptr);
    int reacted = 0;
    const QMetaObject::Connection reaction = QObject::connect(
            signalsSource, &EventSource::eventOccurred, object, [&](const Event &e) {
                if (e.category == u"poked") {
                    ++reacted;
                    Q_EMIT object->nudged(5);
                }
            });
    Q_EMIT object->poked();
    QObject::disconnect(reaction);
    EXPECT_EQ(reacted, 1);
    const QString t = eventsSince(w);
    EXPECT_TRUE(t.contains(QStringLiteral("poked()"))) << t.toStdString();
    EXPECT_FALSE(t.contains(QStringLiteral("nudged(5)"))) << t.toStdString();
}

TEST_F(SignalTest, NameWatchesEveryOverloadAndSignatureOnlyOne)
{
    const QJsonObject all = watch(QStringLiteral("emitter"), QStringLiteral("pinged"));
    EXPECT_EQ(all.value(QStringLiteral("signals")).toArray().size(), 2);
    const QJsonObject one =
            watch(QStringLiteral("emitter"), QStringLiteral("pinged(int, const QString &)"));
    EXPECT_EQ(one.value(QStringLiteral("signals")).toArray(),
              QJsonArray{ QStringLiteral("pinged(int,QString)") });

    Q_EMIT object->pinged(3, QStringLiteral("x"));
    Q_EMIT object->pinged();
    const QString t = eventsSince(all);
    EXPECT_EQ(t.count(QStringLiteral("pinged(3, \"x\")")), 2) << t.toStdString(); // both watches
    EXPECT_EQ(t.count(QRegularExpression(QStringLiteral(R"(pinged\(\); by [^\n]* \{)"))), 1)
            << t.toStdString(); // the message, not the data
}

TEST_F(SignalTest, ArgumentsJsonCannotExpressDontBreakIt)
{
    const QJsonObject w = watch(QStringLiteral("emitter"), QStringLiteral("sentOpaque"));
    Q_EMIT object->sentOpaque(Opaque{ 7 });
    EXPECT_TRUE(eventsSince(w).contains(QStringLiteral("sentOpaque(")))
            << eventsSince(w).toStdString();
}

TEST_F(SignalTest, Errors)
{
    EXPECT_TRUE(fails(QStringLiteral("signal_watch"),
                      { { QStringLiteral("object"), QStringLiteral("nobody") },
                        { QStringLiteral("signal"), QStringLiteral("x") } }));
    const QString unknown = text(QStringLiteral("signal_watch"),
                                 { { QStringLiteral("object"), QStringLiteral("emitter") },
                                   { QStringLiteral("signal"), QStringLiteral("nosuch") } });
    EXPECT_TRUE(unknown.contains(QStringLiteral("no signal 'nosuch'"))) << unknown.toStdString();
    EXPECT_TRUE(unknown.contains(QStringLiteral("pinged")))
            << unknown.toStdString(); // lists what there is
    // A slot is not a signal.
    EXPECT_TRUE(fails(QStringLiteral("signal_watch"),
                      { { QStringLiteral("object"), QStringLiteral("emitter") },
                        { QStringLiteral("signal"), QStringLiteral("poke") } }));

    EXPECT_TRUE(fails(QStringLiteral("signal_unwatch"), { }));
    EXPECT_TRUE(text(QStringLiteral("signal_unwatch"), { { QStringLiteral("watch"), 1e300 } })
                        .contains(QStringLiteral("Active watches: none")));
}

TEST_F(SignalTest, UnwatchStopsEvents)
{
    const QJsonObject w = watch(QStringLiteral("emitter"), QStringLiteral("poked"));
    const int id = w.value(QStringLiteral("watch")).toInt();
    EXPECT_TRUE(text(QStringLiteral("signal_unwatch"), { { QStringLiteral("watch"), id } })
                        .contains(QStringLiteral("poked()")));
    object->poke();
    EXPECT_FALSE(eventsSince(w).contains(QStringLiteral("poked()")));
    EXPECT_TRUE(fails(QStringLiteral("signal_unwatch"), { { QStringLiteral("watch"), id } }));

    watch(QStringLiteral("emitter"), QStringLiteral("poked"));
    watch(QStringLiteral("emitter"), QStringLiteral("pinged"));
    EXPECT_TRUE(text(QStringLiteral("signal_unwatch"), { { QStringLiteral("all"), true } })
                        .contains(QStringLiteral("Ended 2")));
}

TEST_F(SignalTest, WatchEndsWithTheObject)
{
    const auto *temp = new TestObject(object, QStringLiteral("temporary"));
    const QJsonObject w = watch(QStringLiteral("temporary"), QStringLiteral("poked"));
    const int id = w.value(QStringLiteral("watch")).toInt();
    delete temp;
    const QString t = eventsSince(w);
    EXPECT_TRUE(t.contains(QStringLiteral("was destroyed; watch %1 ended").arg(id)))
            << t.toStdString();
    EXPECT_TRUE(fails(QStringLiteral("signal_unwatch"), { { QStringLiteral("watch"), id } }));
}

TEST_F(SignalTest, WatchingDestroyedNamesTheObjectByItsId)
{
    // Found by the chaos test (design 0029): the argument of destroyed(QObject*) is the object
    // being destroyed, and taking a QPointer to it was a use-after-free (AddressSanitizer).
    const auto *temp = new TestObject(object, QStringLiteral("doomed"));
    const QString id = ObjectTree::idFor(temp);
    const QJsonObject w = watch(QStringLiteral("doomed"), QStringLiteral("destroyed(QObject*)"));
    ASSERT_FALSE(w.isEmpty());
    delete temp;
    const QString t = eventsSince(w);
    EXPECT_TRUE(t.contains(QStringLiteral("destroyed(\"%1\")").arg(id)) || t.contains(id))
            << t.toStdString();
}

TEST_F(SignalTest, WatchLimit)
{
    for (int i = 0; i < 64; ++i)
        ASSERT_FALSE(watch(QStringLiteral("emitter"), QStringLiteral("poked")).isEmpty()) << i;
    const QString t = text(QStringLiteral("signal_watch"),
                           { { QStringLiteral("object"), QStringLiteral("emitter") },
                             { QStringLiteral("signal"), QStringLiteral("poked") } });
    EXPECT_TRUE(t.contains(QStringLiteral("Too many watches"))) << t.toStdString();
}

// An object of another thread can be watched: test_workerobjects.cpp (design 0059).

TEST_F(SignalTest, InstallingTwiceKeepsOneSourceAndTheWatches)
{
    const QJsonObject w = watch(QStringLiteral("emitter"), QStringLiteral("poked"));
    const auto sourcesBefore = server.eventSources().size();
    installIntrospectionTools(server);
    EXPECT_EQ(server.eventSources().size(), sourcesBefore);
    object->poke();
    EXPECT_TRUE(eventsSince(w).contains(QStringLiteral("poked()")));
}

TEST_F(SignalTest, DefaultArgumentClonesAreLeftOutByName)
{
    // TestObject::nudged(int amount = 1): moc also generates nudged(), emitted along with it.
    const QJsonObject byName = watch(QStringLiteral("emitter"), QStringLiteral("nudged"));
    EXPECT_EQ(byName.value(QStringLiteral("signals")).toArray(),
              QJsonArray{ QStringLiteral("nudged(int)") });
    const QJsonObject clone = watch(QStringLiteral("emitter"), QStringLiteral("nudged()"));
    EXPECT_EQ(clone.value(QStringLiteral("signals")).toArray(),
              QJsonArray{ QStringLiteral("nudged()") });
    Q_EMIT object->nudged(5);
    const QString t = eventsSince(byName);
    EXPECT_EQ(t.count(QRegularExpression(QStringLiteral(R"(nudged\(5\); by [^\n]* \{)"))), 1)
            << t.toStdString();
}

TEST_F(SignalTest, EmissionsFromAnotherThreadAreRecordedOnTheMainThread)
{
    // Regression: a worker emitting a main-thread object's signal ran the JSON
    // conversion and the recursion guard on the worker.
    const QJsonObject w = watch(QStringLiteral("emitter"), QStringLiteral("pinged(int,QString)"));
    std::thread worker([this] { Q_EMIT object->pinged(5, QStringLiteral("from a worker")); });
    worker.join();
    const QString t = eventsSince(w);
    EXPECT_TRUE(t.contains(QStringLiteral("pinged(5, \"from a worker\")"))) << t.toStdString();
}

// --- signal_trace_start -------------------------------------------------------------

namespace {

/// @brief Fixture for signal_trace_start: SignalTest plus helpers to start and stop traces.
class TraceTest : public SignalTest
{
protected:
    /// @brief Starts a trace on @p spec with @p extra arguments; returns its structured result.
    QJsonObject start(const QString &spec, QJsonObject extra = { })
    {
        extra.insert(QStringLiteral("object"), spec);
        return call(QStringLiteral("signal_trace_start"), extra)
                .value(QStringLiteral("structuredContent"))
                .toObject();
    }
    /// @brief Stops trace @p traceResult and returns the whole result.
    QJsonObject stop(const QJsonObject &traceResult)
    {
        spin(20); // follow-ups and emissions from other threads are queued
        return call(QStringLiteral("signal_trace_stop"),
                    { { QStringLiteral("trace"), traceResult.value(QStringLiteral("trace")) } });
    }
    /// @brief The summary text of stop().
    static QString summary(const QJsonObject &stopResult) { return resultText(stopResult); }
};

} // namespace

TEST_F(TraceTest, ToolsAreInstalled)
{
    EXPECT_TRUE(server.hasTool(QStringLiteral("signal_trace_start")));
    EXPECT_TRUE(server.hasTool(QStringLiteral("signal_trace_stop")));
}

TEST_F(TraceTest, RecordsEverySignalOfTheSubtree)
{
    auto *child = new TestObject(object, QStringLiteral("child"));
    const QString emitter =
            ObjectTree::describeBrief(object); // as the trace names it: as it started
    const QJsonObject t = start(QStringLiteral("emitter"));
    EXPECT_EQ(t.value(QStringLiteral("objects")).toInt(), 2);
    EXPECT_GT(t.value(QStringLiteral("connections")).toInt(), 4);

    object->poke();
    Q_EMIT object->pinged(3, QStringLiteral("x"));
    Q_EMIT child->pinged();
    Q_EMIT child->pinged();
    object->setObjectName(QStringLiteral("renamed"));

    const QString events = eventsSince(t);
    EXPECT_TRUE(events.contains(QStringLiteral("pinged(3, \"x\")"))) << events.toStdString();

    const QJsonObject result = stop(t);
    const QString s = summary(result);
    EXPECT_TRUE(s.contains(QStringLiteral("5 emission(s) of 4 signal(s) from 2 object(s)")))
            << s.toStdString();
    EXPECT_TRUE(s.contains(QStringLiteral("1x ") + emitter + QStringLiteral(" poked() (#1)")))
            << s.toStdString();
    EXPECT_TRUE(s.contains(QStringLiteral("2x ") + ObjectTree::describeBrief(child)
                           + QStringLiteral(" pinged() (#3..#4)")))
            << s.toStdString();
    EXPECT_TRUE(s.contains(QStringLiteral("objectNameChanged(QString) (#5)"))) << s.toStdString();
    // In the order they first fired.
    EXPECT_LT(s.indexOf(QStringLiteral("poked()")), s.indexOf(QStringLiteral("pinged(int")));
    const QJsonObject sc = result.value(QStringLiteral("structuredContent")).toObject();
    EXPECT_EQ(sc.value(QStringLiteral("emissions")).toInt(), 5);
    EXPECT_EQ(sc.value(QStringLiteral("signals")).toArray().size(), 4);

    // Stopping again gives the same summary; an unknown trace is an error.
    EXPECT_EQ(summary(stop(t)), s);
    EXPECT_TRUE(fails(QStringLiteral("signal_trace_stop"), { { QStringLiteral("trace"), 999 } }));
}

TEST_F(TraceTest, FollowsObjectsCreatedDuringTheTrace)
{
    const QJsonObject t = start(QStringLiteral("emitter"));
    auto *late = new TestObject(object, QStringLiteral("late"));
    spin(20); // connected once the event loop runs, after its constructor
    Q_EMIT late->pinged(1, QStringLiteral("late"));
    const QString s = summary(stop(t));
    EXPECT_TRUE(
            s.contains(ObjectTree::describeBrief(late) + QStringLiteral(" pinged(int,QString)")))
            << s.toStdString();
}

TEST_F(TraceTest, FiltersByNameAndDepth)
{
    auto *child = new TestObject(object, QStringLiteral("child"));
    const QJsonObject t = start(QStringLiteral("emitter"),
                                { { QStringLiteral("signals"), QStringLiteral("^pinged$") },
                                  { QStringLiteral("depth"), 0 } });
    EXPECT_EQ(t.value(QStringLiteral("objects")).toInt(), 1);
    EXPECT_EQ(t.value(QStringLiteral("connections")).toInt(), 2); // both overloads
    object->poke();
    Q_EMIT object->pinged();
    Q_EMIT child->pinged();
    const QString s = summary(stop(t));
    EXPECT_TRUE(s.contains(QStringLiteral("1 emission(s)"))) << s.toStdString();

    const QJsonObject excluding = start(QStringLiteral("emitter"),
                                        { { QStringLiteral("exclude"), QStringLiteral("ping") } });
    Q_EMIT object->pinged();
    object->poke();
    const QString e = summary(stop(excluding));
    EXPECT_FALSE(e.contains(QStringLiteral("pinged"))) << e.toStdString();
    EXPECT_TRUE(e.contains(QStringLiteral("poked()"))) << e.toStdString();

    EXPECT_TRUE(fails(QStringLiteral("signal_trace_start"),
                      { { QStringLiteral("object"), QStringLiteral("emitter") },
                        { QStringLiteral("signals"), QStringLiteral("(") } }));
    EXPECT_TRUE(fails(QStringLiteral("signal_trace_start"),
                      { { QStringLiteral("object"), QStringLiteral("nobody") } }));
}

TEST_F(TraceTest, EndsByItselfAndWithItsRoot)
{
    const QJsonObject timed =
            start(QStringLiteral("emitter"), { { QStringLiteral("durationMs"), 30 } });
    spin(150);
    Q_EMIT object->pinged(); // after the end: not counted
    const QString s = summary(stop(timed));
    EXPECT_TRUE(s.contains(QStringLiteral("(after 30 ms)"))) << s.toStdString();
    EXPECT_TRUE(s.contains(QStringLiteral("Nothing was emitted."))) << s.toStdString();

    const auto *child = new TestObject(object, QStringLiteral("child"));
    const QJsonObject rooted = start(QStringLiteral("emitter/child"));
    delete child;
    const QString r = summary(stop(rooted));
    EXPECT_TRUE(r.contains(QStringLiteral("its root was destroyed"))) << r.toStdString();
}

TEST_F(TraceTest, LimitsWhatItRecordsAsEvents)
{
    // Seven objects, each emitting 100 times: 500 of the 700 are recorded.
    QList<TestObject *> emitters{ object };
    for (int i = 0; i < 6; ++i)
        emitters << new TestObject(object, QStringLiteral("child%1").arg(i));
    const QJsonObject t = start(QStringLiteral("emitter"));
    for (TestObject *e : std::as_const(emitters)) {
        for (int i = 0; i < 100; ++i)
            Q_EMIT e->pinged(i, QString());
    }
    const QString s = summary(stop(t));
    EXPECT_TRUE(s.contains(QStringLiteral("700 emission(s)"))) << s.toStdString();
    EXPECT_TRUE(s.contains(QStringLiteral("500 recorded as events"))) << s.toStdString();
    EXPECT_TRUE(s.contains(QStringLiteral("(limit 100 per signal, 500 per trace): 200.")))
            << s.toStdString();
    EXPECT_FALSE(s.contains(QStringLiteral("Reached the limit"))) << s.toStdString();
}

TEST_F(TraceTest, AFrequentSignalLeavesRoomForTheRareOnes)
{
    const QJsonObject t = start(QStringLiteral("emitter"));
    for (int i = 0; i < 300; ++i)
        Q_EMIT object->pinged(i, QString());
    object->poke();
    object->poke();
    const QJsonObject result = stop(t);
    const QString s = summary(result);
    EXPECT_TRUE(s.contains(QStringLiteral("300x "))) << s.toStdString();
    EXPECT_TRUE(s.contains(QStringLiteral("102 recorded as events"))) << s.toStdString();
    EXPECT_TRUE(s.contains(QStringLiteral("Reached the limit of 100 per signal: ")
                           + ObjectTree::describeBrief(object)
                           + QStringLiteral(" pinged(int,QString)")))
            << s.toStdString();

    const QJsonArray rows = result.value(QStringLiteral("structuredContent"))
                                    .toObject()
                                    .value(QStringLiteral("signals"))
                                    .toArray();
    ASSERT_EQ(rows.size(), 2);
    for (const auto &v : rows) {
        const QJsonObject row = v.toObject();
        const bool pinged = row.value(QStringLiteral("signal")).toString().startsWith(u"pinged");
        EXPECT_EQ(row.value(QStringLiteral("recorded")).toInt(), pinged ? 100 : 2);
        EXPECT_EQ(row.value(QStringLiteral("capped")).toBool(), pinged);
    }
    // The rare signal's emissions are among the events.
    const QString poked =
            text(QStringLiteral("event_read"),
                 { { QStringLiteral("sources"), QJsonArray{ QStringLiteral("signals") } },
                   { QStringLiteral("sinceSequence"), t.value(QStringLiteral("lastSequence")) },
                   { QStringLiteral("regex"), QStringLiteral("poked") } });
    EXPECT_EQ(poked.count(QStringLiteral("\"signal\":\"poked()\"")), 2) << poked.toStdString();
}

TEST_F(TraceTest, AtMostFourTracesAtOnce)
{
    for (int i = 0; i < 4; ++i)
        EXPECT_TRUE(start(QStringLiteral("emitter")).contains(QStringLiteral("trace")));
    const QString refused = text(QStringLiteral("signal_trace_start"),
                                 { { QStringLiteral("object"), QStringLiteral("emitter") } });
    EXPECT_TRUE(refused.contains(QStringLiteral("Too many traces"))) << refused.toStdString();
}

TEST_F(TraceTest, EmissionsFromAnotherThreadAreCounted)
{
    const QJsonObject t = start(QStringLiteral("emitter"));
    std::thread worker([this] { Q_EMIT object->pinged(9, QStringLiteral("worker")); });
    worker.join();
    const QString s = summary(stop(t));
    EXPECT_TRUE(s.contains(QStringLiteral("1x ") + ObjectTree::describeBrief(object)
                           + QStringLiteral(" pinged(int,QString)")))
            << s.toStdString();
}

namespace {

/// @brief The structured "trace" events of the "signals" source after @p since.
QList<QJsonObject> traceEvents(LocalClient &client, const QJsonValue &since)
{
    const QJsonObject r = client.callTool(
            QStringLiteral("event_read"),
            { { QStringLiteral("sources"), QJsonArray{ QStringLiteral("signals") } },
              { QStringLiteral("sinceSequence"), since } });
    QList<QJsonObject> found;
    for (const auto &e : r.value(QStringLiteral("structuredContent"))
                                 .toObject()
                                 .value(QStringLiteral("events"))
                                 .toArray()) {
        if (e.toObject().value(QStringLiteral("category")).toString() == QLatin1String("trace"))
            found << e.toObject().value(QStringLiteral("data")).toObject();
    }
    return found;
}

/// @brief The set installed in Qt now, if Qt's variable was found and the set has
///        callbacks: when its last trace ends, Sonde leaves a set without any, never
///        nullptr, which Qt may be about to use.
Detail::SignalSpyCallbacks *installedSet()
{
    const auto *set = Detail::signalSpyCallbackSet();
    Detail::SignalSpyCallbacks *installed = set ? set->load() : nullptr;
    return installed && installed->signalBegin ? installed : nullptr;
}

} // namespace

TEST_F(TraceTest, ASignalEmittedInsideASlotComesAfterItsCause)
{
    // Design 0086: the application's slot, connected before the trace, emits another traced
    // signal. Heard through connections, that one came first; as the signals began, it
    // comes second, inside the first.
    if (!Detail::signalSpyCallbackSet())
        GTEST_SKIP() << "this Qt doesn't export qt_signal_spy_callback_set";
    auto *child = new TestObject(object, QStringLiteral("child"));
    QObject::connect(object, &TestObject::poked, child, [child] { Q_EMIT child->pinged(); });
    const QJsonObject t = start(QStringLiteral("emitter"));
    EXPECT_EQ(t.value(QStringLiteral("order")).toString(), QStringLiteral("began"));
    EXPECT_NE(installedSet(), nullptr);

    object->poke();
    Q_EMIT object->pinged(1, QStringLiteral("after"));

    const QList<QJsonObject> events = traceEvents(*client, t.value(QStringLiteral("lastSequence")));
    ASSERT_EQ(events.size(), 3);
    EXPECT_EQ(events.at(0).value(QStringLiteral("signal")).toString(), QStringLiteral("poked()"));
    EXPECT_FALSE(events.at(0).contains(QStringLiteral("in")));
    EXPECT_EQ(events.at(1).value(QStringLiteral("signal")).toString(), QStringLiteral("pinged()"));
    EXPECT_EQ(events.at(1).value(QStringLiteral("emission")).toInt(), 2);
    EXPECT_EQ(events.at(1).value(QStringLiteral("in")).toInt(), 1);
    EXPECT_FALSE(events.at(2).contains(QStringLiteral("in")));

    const QJsonObject result = stop(t);
    EXPECT_EQ(result.value(QStringLiteral("structuredContent"))
                      .toObject()
                      .value(QStringLiteral("order"))
                      .toString(),
              QStringLiteral("began"));
    const QString s = summary(result);
    const QString emitter = ObjectTree::describeBrief(object);
    EXPECT_TRUE(s.contains(QStringLiteral("In the order they began:\n  #1 ") + emitter
                           + QStringLiteral(" poked()\n    #2 ")))
            << s.toStdString();
    EXPECT_TRUE(s.contains(QStringLiteral("\n  #3 ") + emitter + QStringLiteral(" pinged(1")))
            << s.toStdString();
    EXPECT_EQ(installedSet(), nullptr); // Sonde's callbacks went with the last trace
}

TEST_F(TraceTest, NestingOnAWorkerThreadIsItsOwn)
{
    if (!Detail::signalSpyCallbackSet())
        GTEST_SKIP() << "this Qt doesn't export qt_signal_spy_callback_set";
    QObject::connect(
            object, &TestObject::poked, object, [this] { Q_EMIT object->pinged(); },
            Qt::DirectConnection);
    const QJsonObject t = start(QStringLiteral("emitter"));
    std::thread worker([this] { object->poke(); });
    worker.join();
    object->poke(); // on the main thread: not inside the worker's
    spin(20);
    const QList<QJsonObject> events = traceEvents(*client, t.value(QStringLiteral("lastSequence")));
    ASSERT_EQ(events.size(), 4);
    QHash<int, QJsonObject> byNumber;
    for (const QJsonObject &e : events)
        byNumber.insert(e.value(QStringLiteral("emission")).toInt(), e);
    EXPECT_EQ(byNumber.value(2).value(QStringLiteral("in")).toInt(), 1);
    EXPECT_EQ(byNumber.value(4).value(QStringLiteral("in")).toInt(), 3);
    stop(t);
}

TEST_F(TraceTest, AnotherToolsCallbacksAreLeftAlone)
{
    // Design 0086: Sonde never replaces or removes a set it didn't install; the trace uses
    // connections, and says why.
    auto *installed = Detail::signalSpyCallbackSet();
    if (!installed)
        GTEST_SKIP() << "this Qt doesn't export qt_signal_spy_callback_set";
    static Detail::SignalSpyCallbacks other; // a tool's: calls nothing
    Detail::SignalSpyCallbacks *const before = installed->exchange(&other);
    const QJsonObject r = call(QStringLiteral("signal_trace_start"),
                               { { QStringLiteral("object"), QStringLiteral("emitter") } });
    const QJsonObject t = r.value(QStringLiteral("structuredContent")).toObject();
    EXPECT_EQ(t.value(QStringLiteral("order")).toString(), QStringLiteral("heard"));
    EXPECT_TRUE(
            resultText(r).contains(QStringLiteral("another tool holds Qt's signal-spy callbacks")))
            << resultText(r).toStdString();
    object->poke();
    object->poke();
    const QJsonObject result = stop(t);
    EXPECT_EQ(installed->load(), &other);
    installed->store(before);
    EXPECT_EQ(result.value(QStringLiteral("structuredContent"))
                      .toObject()
                      .value(QStringLiteral("order"))
                      .toString(),
              QStringLiteral("heard"));
    EXPECT_TRUE(summary(result).contains(QStringLiteral("In the order the trace heard them")))
            << summary(result).toStdString();
}

TEST_F(TraceTest, TwoTracesEndedInEitherOrderLeaveNoSet)
{
    if (!Detail::signalSpyCallbackSet())
        GTEST_SKIP() << "this Qt doesn't export qt_signal_spy_callback_set";
    for (const bool firstEndsFirst : { true, false }) {
        const QJsonObject a = start(QStringLiteral("emitter"));
        const QJsonObject b = start(QStringLiteral("emitter"));
        EXPECT_NE(installedSet(), nullptr);
        object->poke();
        stop(firstEndsFirst ? a : b);
        EXPECT_NE(installedSet(), nullptr);
        const QJsonObject last = stop(firstEndsFirst ? b : a);
        EXPECT_EQ(installedSet(), nullptr);
        // Each trace numbered the emission itself.
        EXPECT_EQ(last.value(QStringLiteral("structuredContent"))
                          .toObject()
                          .value(QStringLiteral("emissions"))
                          .toInt(),
                  1);
    }
}

TEST_F(TraceTest, HandlersHaveAWellFormedMetaObject)
{
    // The handler's meta-object is built at runtime: one slot per traced signal,
    // named after it. Check that Qt reads it as moc's own.
    const QJsonObject t = start(QStringLiteral("emitter"),
                                { { QStringLiteral("signals"), QStringLiteral("^(poked|pinged)$") },
                                  { QStringLiteral("depth"), 0 } });
    const auto handlers = [this] {
        QList<const QObject *> found;
        for (const EventSource *s : server.eventSources()) {
            for (const QObject *o : s->findChildren<QObject *>()) {
                if (qstrcmp(o->metaObject()->className(), "SondeSignalTrace") == 0)
                    found << o;
            }
        }
        return found;
    };
    ASSERT_EQ(handlers().size(), 1);
    const QObject *handler = handlers().constFirst();
    const QMetaObject *mo = handler->metaObject();
    EXPECT_EQ(mo->superClass(), &QObject::staticMetaObject);
    EXPECT_EQ(mo->methodCount() - mo->methodOffset(), 3); // poked(), and both pinged overloads
    QStringList slotNames;
    for (int i = mo->methodOffset(); i < mo->methodCount(); ++i) {
        const QMetaMethod m = mo->method(i);
        EXPECT_EQ(m.methodType(), QMetaMethod::Slot);
        EXPECT_EQ(m.access(), QMetaMethod::Public);
        EXPECT_EQ(m.parameterCount(), 0);
        EXPECT_EQ(m.returnMetaType(), QMetaType::fromType<void>());
        slotNames << QString::fromLatin1(m.methodSignature());
    }
    slotNames.sort();
    EXPECT_EQ(slotNames,
              QStringList({ QStringLiteral("pinged()"), QStringLiteral("pinged()"),
                            QStringLiteral("poked()") }));
    stop(t);
    spin(20); // handlers are deleted later
    EXPECT_TRUE(handlers().isEmpty());
}

namespace {

/// @brief How many "event filter cannot be in a different thread" warnings Qt gave.
std::atomic<int> &otherThreadFilterWarnings()
{
    static std::atomic<int> count{ 0 };
    return count;
}

/// @brief Counts those warnings, on any thread.
void countFilterWarnings(QtMsgType /*type*/, const QMessageLogContext & /*context*/,
                         const QString &message)
{
    if (message.contains(QLatin1String("event filter cannot be in a different thread")))
        ++otherThreadFilterWarnings();
}

} // namespace

// A traced object that moves to another thread takes the trace's event filter off as it
// goes, on its old thread. Ending the trace then doesn't write the filter list that the new
// thread reads on every event (a data race the chaos test found under ThreadSanitizer), and
// the new thread isn't warned about a filter of another thread on each event.
TEST_F(TraceTest, AnObjectThatMovesThreadsTakesTheFilterOffAsItGoes)
{
    auto *mover = new QObject(object);
    mover->setObjectName(QStringLiteral("mover"));
    const QJsonObject t = start(QStringLiteral("mover"));
    ASSERT_TRUE(t.contains(QStringLiteral("trace"))) << QJsonDocument(t).toJson().toStdString();

    QThread thread;
    thread.start();
    mover->setParent(nullptr);
    mover->moveToThread(&thread);
    otherThreadFilterWarnings() = 0;
    const QtMessageHandler original = qInstallMessageHandler(countFilterWarnings);
    // Events delivered to it on its new thread while the trace ends on this one.
    std::atomic<bool> done{ false };
    std::thread poster([mover, &done] {
        while (!done)
            QCoreApplication::postEvent(mover, new QEvent(QEvent::User));
    });
    const QString s = summary(stop(t));
    done = true;
    poster.join();
    QMetaObject::invokeMethod(mover, [mover] { delete mover; }, Qt::BlockingQueuedConnection);
    qInstallMessageHandler(original);
    thread.quit();
    thread.wait();
    EXPECT_EQ(otherThreadFilterWarnings().load(), 0);
    EXPECT_FALSE(s.isEmpty());
}

TEST(SignalWatchLifetime, AnEmissionQueuedBeforeTheSourceWentIsDropped)
{
    // A worker emits a main-thread object's signal: the event is made later, on
    // the main thread. By then the "signals" source may have gone with its server.
    auto *object = new TestObject(QCoreApplication::instance(), QStringLiteral("outliving"));
    {
        Server server;
        installIntrospectionTools(server);
        const QString name = uniqueName(QStringLiteral("outliving"));
        ASSERT_TRUE(server.listenLocal(name));
        {
            LocalClient client(name);
            client.initialize();
            const QJsonObject r = client.callTool(
                    QStringLiteral("signal_watch"),
                    { { QStringLiteral("object"), QStringLiteral("outliving") },
                      { QStringLiteral("signal"), QStringLiteral("pinged(int,QString)") } });
            ASSERT_FALSE(r.value(QStringLiteral("isError")).toBool());
            std::thread worker([object] { Q_EMIT object->pinged(1, QStringLiteral("late")); });
            worker.join();
        }
    }
    QCoreApplication::processEvents(); // the queued emission, with no source left
    delete object;
    QCoreApplication::processEvents(); // the watcher goes with its object
}

// --- object_inspect's connections (design 0125) ---------------------------------------------

TEST_F(SignalTest, InspectListsWhatASignalIsConnectedTo)
{
    QObject receiver;
    receiver.setObjectName(QStringLiteral("listener"));
    QObject::connect(object, SIGNAL(poked()), &receiver, SLOT(deleteLater()), Qt::QueuedConnection);
    QObject::connect(object, &TestObject::poked, &receiver, [] { });
    const QString t = text(QStringLiteral("object_inspect"),
                           { { QStringLiteral("object"), QStringLiteral("emitter") },
                             { QStringLiteral("filter"), QStringLiteral("poked") },
                             { QStringLiteral("connections"), true } });
    const QString id = ObjectTree::idFor(&receiver);
    EXPECT_TRUE(t.contains(QStringLiteral("  void poked()\n    -> %1 QObject#listener  "
                                          "deleteLater()  queued\n    -> %1 QObject#listener  ")
                                   .arg(id)))
            << t.toStdString();
    EXPECT_TRUE(t.contains(QStringLiteral("  auto"))) << t.toStdString();
}

TEST_F(SignalTest, InspectWithoutConnectionsListsNone)
{
    const QObject receiver;
    QObject::connect(object, &TestObject::poked, &receiver, &QObject::deleteLater);
    const QString t = text(QStringLiteral("object_inspect"),
                           { { QStringLiteral("object"), QStringLiteral("emitter") },
                             { QStringLiteral("filter"), QStringLiteral("poked") } });
    EXPECT_FALSE(t.contains(QStringLiteral("->"))) << t.toStdString();
}

TEST_F(SignalTest, InspectCountsAWatchsConnectionAsSondesOwn)
{
    const QObject receiver;
    QObject::connect(object, &TestObject::poked, &receiver, &QObject::deleteLater);
    ASSERT_FALSE(watch(QStringLiteral("emitter"), QStringLiteral("poked()")).isEmpty());
    const QString t = text(QStringLiteral("object_inspect"),
                           { { QStringLiteral("object"), QStringLiteral("emitter") },
                             { QStringLiteral("filter"), QStringLiteral("poked") },
                             { QStringLiteral("connections"), true } });
    EXPECT_TRUE(t.contains(QStringLiteral("  void poked() (and 1 of Sonde's own)\n    -> ")))
            << t.toStdString();
    EXPECT_EQ(t.count(QStringLiteral("->")), 1) << t.toStdString();
}

TEST_F(SignalTest, InspectGivesConnectionsAsData)
{
    const QObject receiver;
    QObject::connect(object, SIGNAL(nudged(int)), &receiver, SLOT(deleteLater()));
    const QJsonObject r =
            client->callToolWithMeta(QStringLiteral("object_inspect"),
                                     { { QStringLiteral("object"), QStringLiteral("emitter") },
                                       { QStringLiteral("filter"), QStringLiteral("nudged") },
                                       { QStringLiteral("connections"), true } },
                                     { { QStringLiteral("sonde/structured"), true } });
    const QJsonArray signalList = r.value(QStringLiteral("structuredContent"))
                                          .toObject()
                                          .value(QStringLiteral("signals"))
                                          .toArray();
    // nudged() is a clone of nudged(int): Qt keeps its connections there, and it isn't listed.
    ASSERT_EQ(signalList.size(), 1) << QJsonDocument(r).toJson().toStdString();
    const QJsonObject nudged = signalList.at(0).toObject();
    EXPECT_EQ(nudged.value(QStringLiteral("signature")), QStringLiteral("nudged(int)"));
    const QJsonArray rows = nudged.value(QStringLiteral("connections")).toArray();
    ASSERT_EQ(rows.size(), 1);
    const QJsonObject row = rows.at(0).toObject();
    EXPECT_EQ(row.value(QStringLiteral("receiver")), ObjectTree::idFor(&receiver));
    EXPECT_EQ(row.value(QStringLiteral("slot")), QStringLiteral("deleteLater()"));
    EXPECT_EQ(row.value(QStringLiteral("type")), QStringLiteral("auto"));
    EXPECT_FALSE(row.contains(QStringLiteral("otherThread")));
}

TEST_F(SignalTest, InspectSaysWhyConnectionsCantBeListed)
{
    Sonde::Detail::forceConnectionsProblemForTest(QStringLiteral("a test said so"));
    const QString t = text(QStringLiteral("object_inspect"),
                           { { QStringLiteral("object"), QStringLiteral("emitter") },
                             { QStringLiteral("connections"), true } });
    Sonde::Detail::forceConnectionsProblemForTest({ });
    EXPECT_TRUE(t.contains(QStringLiteral("Note: connections aren't listed: a test said so.")))
            << t.toStdString();
    EXPECT_FALSE(t.contains(QStringLiteral("->"))) << t.toStdString();
}

// Design 0196: "stacks": true folds Qt's frames, and the first folded line gives the call
// that reads that event unfolded; "full" has every frame.
TEST_F(SignalTest, AFoldedStackSaysHowToSeeItWhole)
{
    const QJsonObject watched = watch(QStringLiteral("emitter"), QStringLiteral("poked"));
    QTimer::singleShot(0, object, &TestObject::poke); // from inside Qt's event loop
    ASSERT_TRUE(waitUntil([&] { return object->pokes == 1; }));
    spin(20);
    const QJsonObject since{ { QStringLiteral("sources"), QJsonArray{ QStringLiteral("signals") } },
                             { QStringLiteral("sinceSequence"),
                               watched.value(QStringLiteral("lastSequence")) } };
    QJsonObject foldedArgs = since;
    foldedArgs.insert(QStringLiteral("stacks"), true);
    const QJsonArray folded = call(QStringLiteral("event_read"), foldedArgs)
                                      .value(QStringLiteral("structuredContent"))
                                      .toObject()
                                      .value(QStringLiteral("events"))
                                      .toArray();
    ASSERT_EQ(folded.size(), 1);
    const QJsonObject event = folded.at(0).toObject();
    const QString message = event.value(QStringLiteral("message")).toString();
    const auto sequence = event.value(QStringLiteral("sequence")).toInteger();
    const QRegularExpression hint(
            QStringLiteral("\\.\\.\\. \\d+ frames in [^\\n]*; event_read \\{\"sinceSequence\": %1, "
                           "\"limit\": 1, \"stacks\": \"full\"\\} shows them\\n")
                    .arg(sequence - 1));
    EXPECT_TRUE(hint.match(message).hasMatch()) << message.toStdString();
    EXPECT_EQ(message.count(QStringLiteral("shows them")), 1) << message.toStdString();

    // The call the line gives: that event alone, every frame.
    const QJsonArray full = call(QStringLiteral("event_read"),
                                 { { QStringLiteral("sinceSequence"), sequence - 1 },
                                   { QStringLiteral("limit"), 1 },
                                   { QStringLiteral("stacks"), QStringLiteral("full") } })
                                    .value(QStringLiteral("structuredContent"))
                                    .toObject()
                                    .value(QStringLiteral("events"))
                                    .toArray();
    ASSERT_EQ(full.size(), 1);
    const QJsonObject whole = full.at(0).toObject();
    EXPECT_EQ(whole.value(QStringLiteral("sequence")).toInteger(), sequence);
    const QString wholeMessage = whole.value(QStringLiteral("message")).toString();
    EXPECT_FALSE(wholeMessage.contains(QStringLiteral(" frames in ")))
            << wholeMessage.toStdString();
    const QJsonArray frames = whole.value(QStringLiteral("data"))
                                      .toObject()
                                      .value(QStringLiteral("samples"))
                                      .toArray()
                                      .at(0)
                                      .toObject()
                                      .value(QStringLiteral("frames"))
                                      .toArray();
    EXPECT_GT(frames.size(),
              folded.at(0)
                      .toObject()
                      .value(QStringLiteral("data"))
                      .toObject()
                      .value(QStringLiteral("samples"))
                      .toArray()
                      .at(0)
                      .toObject()
                      .value(QStringLiteral("frames"))
                      .toArray()
                      .size());
    for (const auto &frame : frames) {
        EXPECT_FALSE(frame.toObject().contains(QStringLiteral("folded")));
    }
}

// Design 0196: "stacks" takes true, false or "full", and says so.
TEST_F(SignalTest, StacksRefusesAnotherWord)
{
    const QJsonObject r = call(QStringLiteral("event_read"),
                               { { QStringLiteral("stacks"), QStringLiteral("yes") } });
    EXPECT_TRUE(r.value(QStringLiteral("isError")).toBool());
    EXPECT_TRUE(QJsonDocument(r).toJson().contains(R"(\"stacks\" is true, false or \"full\")"))
            << QJsonDocument(r).toJson().toStdString();
}
