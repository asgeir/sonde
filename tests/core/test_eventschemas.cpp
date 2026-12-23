// The schemas of the built-in event sources' data (design 0075, decision 7): every event of
// log, stalls and signals matches its source's schema, and each field the schema names is
// seen. Focus and handover are in tests/gui/test_eventschemas.cpp.

#include <sonde/eventsource.h>
#include <sonde/introspectiontools.h>
#include <sonde/logeventsource.h>
#include <sonde/objecttree.h>
#include <sonde/server.h>
#include <sonde/stalleventsource.h>

#include "eventsource_p.h"
#include "freeze_p.h"
#include "signalspy_p.h"
#include "jsonschema.h"
#include "testobject.h"
#include "testsupport.h"

#include <QtCore/QElapsedTimer>
#include <QtCore/QJsonDocument>
#include <QtCore/QLoggingCategory>
#include <QtCore/QMutex>
#include <QtCore/QSemaphore>
#include <QtCore/QThread>
#include <QtNetwork/QLocalSocket>

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <functional>
#include <memory>
#include <thread>

using namespace Sonde;
using namespace SondeTest;
using namespace std::chrono_literals;

namespace {

Q_LOGGING_CATEGORY(lcSchemas, "sonde.test.schemas")

/// @brief Checks @p source's schema itself, and each of @p events' data against it.
void expectMatch(const EventSource *source, const QList<Event> &events)
{
    const QJsonObject schema = Detail::eventDataSchema(source);
    const QStringList problems = schemaProblems(schema);
    EXPECT_TRUE(problems.isEmpty()) << problems.join(u'\n').toStdString();
    for (const Event &e : events) {
        const QStringList wrong = schemaMismatches(e.data, schema);
        EXPECT_TRUE(wrong.isEmpty()) << wrong.join(u'\n').toStdString() << "\nin "
                                     << QJsonDocument(e.data).toJson().toStdString();
    }
}

/// @brief The top-level fields of @p events' data.
QSet<QString> fieldsOf(const QList<Event> &events)
{
    QSet<QString> fields;
    for (const Event &e : events) {
        for (auto it = e.data.constBegin(); it != e.data.constEnd(); ++it)
            fields.insert(it.key());
    }
    return fields;
}

/// @brief Collects every event of @p source in @p events, on the thread that emits it.
///        @p events and @p mutex must outlive @p source, which may emit as it goes.
void collect(const EventSource *source, QList<Event> &events, QMutex &mutex)
{
    QObject::connect(
            source, &EventSource::eventOccurred, source,
            [&events, &mutex](const Event &e) {
                const QMutexLocker lock(&mutex);
                events << e;
            },
            Qt::DirectConnection);
}

/// @brief A copy of @p events, taken under @p mutex.
QList<Event> snapshot(const QList<Event> &events, QMutex &mutex)
{
    const QMutexLocker lock(&mutex);
    return events;
}

/// @brief Sends @p message on @p socket and returns the response with @p id, or an empty
///        object. Blocking: for a client thread with no event loop.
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

/// @brief Connects to server @p name on a thread of its own, initializes, calls @p tool with
///        @p arguments, then runs @p after; this thread runs its event loop until all that
///        is done. @return Whether the call was answered.
bool callFromAnotherThread(const QString &name, const QString &tool, const QJsonObject &arguments,
                           const std::function<void()> &after = { })
{
    std::atomic<bool> done{ false };
    std::atomic<bool> answered{ false };
    std::thread client([&] {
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
            const QJsonObject r = exchange(socket,
                                           request(2, QStringLiteral("tools/call"),
                                                   { { QStringLiteral("name"), tool },
                                                     { QStringLiteral("arguments"), arguments } }),
                                           2);
            answered = r.contains(QStringLiteral("result"));
        }
        if (after)
            after();
        done = true;
    });
    waitUntil([&done] { return done.load(); }, 20000);
    client.join();
    return answered.load();
}

/// @brief Blocks the main thread, busy, for @p ms; then until @p until holds, for at most
///        10 s more.
void blockTheMainThread(int ms, const std::function<bool()> &until = { })
{
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < ms || (until && timer.elapsed() < ms + 10000 && !until())) {
        QList<QString> list;
        for (int i = 0; i < 50; ++i)
            list.append(QString::number(i));
        QThread::usleep(200);
    }
}

} // namespace

TEST(EventSchemas, ASourceWithoutOneHasAnyObject)
{
    const EventSource source(QStringLiteral("mine"), QStringLiteral("an application's"));
    EXPECT_EQ(Detail::eventDataSchema(&source),
              (QJsonObject{ { QStringLiteral("type"), QStringLiteral("object") } }));
}

TEST(EventSchemas, TheCheckerFindsWhatIsWrong)
{
    // The checker itself: a wrong type, a missing field, one not in the schema, a value not
    // in an enum, and an array's item.
    const QJsonObject schema = Detail::closedObject(
            { { QStringLiteral("n"), Schema::property(JsonType::Integer, QStringLiteral("N.")) },
              { QStringLiteral("e"),
                Schema::enumProperty({ QStringLiteral("a") }, QStringLiteral("E.")) },
              { QStringLiteral("l"),
                Schema::arrayProperty(Schema::property(JsonType::String, { }),
                                      QStringLiteral("L.")) } },
            { QStringLiteral("n") });
    EXPECT_TRUE(schemaProblems(schema).isEmpty());
    EXPECT_TRUE(schemaMismatches(QJsonObject{ { QStringLiteral("n"), 1 } }, schema).isEmpty());
    EXPECT_EQ(schemaMismatches(QJsonObject{ { QStringLiteral("n"), 1.5 } }, schema).size(), 1);
    EXPECT_EQ(schemaMismatches(QJsonObject{ }, schema).size(), 1);
    EXPECT_EQ(schemaMismatches(
                      QJsonObject{ { QStringLiteral("n"), 1 }, { QStringLiteral("x"), 1 } }, schema)
                      .size(),
              1);
    EXPECT_EQ(schemaMismatches(QJsonObject{ { QStringLiteral("n"), 1 },
                                            { QStringLiteral("e"), QStringLiteral("b") } },
                               schema)
                      .size(),
              1);
    EXPECT_EQ(schemaMismatches(QJsonObject{ { QStringLiteral("n"), 1 },
                                            { QStringLiteral("l"), QJsonArray{ 1 } } },
                               schema)
                      .size(),
              1);
    // And a schema it can't check, or without descriptions.
    EXPECT_FALSE(
            schemaProblems(QJsonObject{ { QStringLiteral("oneOf"), QJsonArray() } }).isEmpty());
    EXPECT_FALSE(schemaProblems(Schema::object({ { QStringLiteral("n"),
                                                   Schema::property(JsonType::Integer, { }) } }))
                         .isEmpty());
}

TEST(EventSchemas, Log)
{
    // Before the source, so they outlive it (see collect()).
    QMutex mutex;
    QList<Event> events;
    LogEventSource source;
    ASSERT_TRUE(source.isActive());
    collect(&source, events, mutex);
    const auto seen = [&](const QString &text) {
        return waitUntil([&] {
            const QList<Event> all = snapshot(events, mutex);
            return std::any_of(all.cbegin(), all.cend(),
                               [&text](const Event &e) { return e.message == text; });
        });
    };

    qInfo("schema: main, default category");
    qCWarning(lcSchemas, "schema: main, a category");
    ASSERT_TRUE(seen(QStringLiteral("schema: main, default category")));
    ASSERT_TRUE(seen(QStringLiteral("schema: main, a category")));
    // From another thread, named and not.
    QThread *named = QThread::create([] { qCInfo(lcSchemas, "schema: a named thread"); });
    named->setObjectName(QStringLiteral("schema-logger"));
    named->start();
    named->wait();
    delete named;
    std::thread([] { qWarning("schema: a thread without a name"); }).join();
    ASSERT_TRUE(seen(QStringLiteral("schema: a named thread")));
    ASSERT_TRUE(seen(QStringLiteral("schema: a thread without a name")));

    const QList<Event> all = snapshot(events, mutex);
    expectMatch(&source, all);
    // file, line and function only where the build records them (debug builds).
    EXPECT_TRUE(fieldsOf(all).contains(QStringLiteral("thread")));
}

TEST(EventSchemas, StallsThatEndedInTheBackground)
{
    // Without a server, nothing is sampled: blockedMs, beganAt and background only.
    // Before the source, so they outlive it (see collect()).
    QMutex mutex;
    QList<Event> events;
    StallEventSource source(150ms);
    source.setBackgroundCheck([] { return true; });
    collect(&source, events, mutex);
    spin(150);
    blockTheMainThread(400);
    ASSERT_TRUE(waitUntil([&] { return !snapshot(events, mutex).isEmpty(); }));
    const QList<Event> all = snapshot(events, mutex);
    expectMatch(&source, all);
    EXPECT_TRUE(fieldsOf(all).contains(QStringLiteral("background")));
}

TEST(EventSchemas, StallsWhileTheyLastWithSamplesAndACause)
{
    // A freeze blocks the main thread on purpose, past ongoingAfter: the event while it
    // lasts (samples, every other thread) and the one that ends it (reportedAt), with a cause.
    // Before the server, so they outlive the source it destroys (see collect()).
    QMutex mutex;
    QList<Event> events;
    Server server;
    installIntrospectionTools(server);
    auto *stalls = new StallEventSource(300ms);
    stalls->setOngoingAfter(600ms);
    collect(stalls, events, mutex);
    server.addEventSource(stalls);
    // Listening starts the stack sampler.
    ASSERT_TRUE(server.listenLocal(uniqueName(QStringLiteral("schemas"))));
    // A thread waiting on a mutex while the main thread is frozen: an idle thread isn't
    // sampled, and on Linux every other thread may be idle, which leaves `threads` out.
    // Held until the events are in, and let go however the test ends.
    QMutex held;
    held.lock();
    std::thread waiter([&held] { const QMutexLocker locker(&held); });
    const std::shared_ptr<void> release(nullptr, [&held, &waiter](void *) {
        held.unlock();
        waiter.join();
    });
    const auto has = [&](const QString &field, bool ongoing) {
        const QList<Event> all = snapshot(events, mutex);
        return std::any_of(all.cbegin(), all.cend(), [&](const Event &e) {
            return e.data.value(QStringLiteral("ongoing")).toBool() == ongoing
                    && e.data.contains(field);
        });
    };
    // Frozen as app_freeze freezes it, until the event while it lasts is in: that event
    // comes from the sampler's thread once it has sampled every other thread, which a
    // loaded machine may take longer to do than any fixed freeze would last.
    Detail::freezeMainThreadUntilForTest([&] { return has(QStringLiteral("cause"), true); }, 30s);
    ASSERT_TRUE(has(QStringLiteral("cause"), true));
    ASSERT_TRUE(waitUntil([&] { return has(QStringLiteral("cause"), false); }, 10000));
    const QList<Event> all = snapshot(events, mutex);
    expectMatch(stalls, all);
    const QSet<QString> fields = fieldsOf(all);
    for (const QString &field :
         { QStringLiteral("ongoing"), QStringLiteral("reportedAt"), QStringLiteral("samples"),
           QStringLiteral("modules"), QStringLiteral("threads") }) {
        EXPECT_TRUE(fields.contains(field)) << field.toStdString();
    }
}

TEST(EventSchemas, StallsWithTheCallsAnsweredDuringThem)
{
    // A tool that blocks the main thread is answered from the worker thread; once it
    // finishes, the stall's event reports it (design 0058).
    // Before the server, so they outlive the source it destroys (see collect()).
    QMutex mutex;
    QList<Event> events;
    Server server(ServerThreading::WorkerThread);
    ServerLimits limits;
    limits.guiResponseTimeout = 300ms;
    limits.blockedCallTimeout = 300ms;
    server.setLimits(limits);
    auto *stalls = new StallEventSource(100ms);
    collect(stalls, events, mutex);
    server.addEventSource(stalls);
    QSemaphore release;
    ToolDefinition stuck;
    stuck.name = QStringLiteral("stuck");
    server.addTool(stuck, [&release](const QJsonObject &) {
        release.acquire(); // blocks the main thread until the client has its answer
        return ToolResult::text(QStringLiteral("finished late"));
    });
    const QString name = uniqueName(QStringLiteral("schemas"));
    ASSERT_TRUE(server.listenLocal(name));
    ASSERT_TRUE(callFromAnotherThread(name, QStringLiteral("stuck"), { },
                                      [&release] { release.release(); }));
    ASSERT_TRUE(waitUntil(
            [&] { return fieldsOf(snapshot(events, mutex)).contains(QStringLiteral("calls")); }));
    expectMatch(stalls, snapshot(events, mutex));
}

TEST(EventSchemas, Signals)
{
    // Before the server, so they outlive the source it destroys (see collect()).
    QMutex mutex;
    QList<Event> events;
    Server server;
    installIntrospectionTools(server);
    const QString name = uniqueName(QStringLiteral("schemas"));
    ASSERT_TRUE(server.listenLocal(name));
    EventSource *source = nullptr;
    for (EventSource *s : server.eventSources()) {
        if (s->name() == QLatin1StringView("signals"))
            source = s;
    }
    ASSERT_TRUE(source);
    collect(source, events, mutex);
    const auto object = std::make_unique<TestObject>(QCoreApplication::instance(),
                                                     QStringLiteral("schemaEmitter"));
    auto doomed = std::make_unique<TestObject>(QCoreApplication::instance(),
                                               QStringLiteral("schemaDoomed"));
    LocalClient client(name);
    client.initialize();
    const auto categoryCount = [&](const QString &category) {
        const QList<Event> all = snapshot(events, mutex);
        return std::count_if(all.cbegin(), all.cend(),
                             [&category](const Event &e) { return e.category == category; });
    };

    // A watched signal's emission, and the end of a watch whose object goes.
    ASSERT_FALSE(client.callTool(QStringLiteral("signal_watch"),
                                 { { QStringLiteral("object"), QStringLiteral("schemaEmitter") },
                                   { QStringLiteral("signal"), QStringLiteral("pinged") } })
                         .value(QStringLiteral("isError"))
                         .toBool());
    Q_EMIT object->pinged(3, QStringLiteral("x"));
    ASSERT_TRUE(waitUntil([&] { return categoryCount(QStringLiteral("pinged")) > 0; }));
    ASSERT_FALSE(client.callTool(QStringLiteral("signal_watch"),
                                 { { QStringLiteral("object"), QStringLiteral("schemaDoomed") },
                                   { QStringLiteral("signal"), QStringLiteral("poked") } })
                         .value(QStringLiteral("isError"))
                         .toBool());
    doomed.reset();
    ASSERT_TRUE(waitUntil([&] { return categoryCount(QStringLiteral("destroyed")) > 0; }));

    // A trace's emission, one inside it (design 0086), and its summary.
    QObject::connect(object.get(), &TestObject::poked, object.get(),
                     [&object] { Q_EMIT object->pinged(); });
    const QJsonObject trace =
            client.callTool(QStringLiteral("signal_trace_start"),
                            { { QStringLiteral("object"), QStringLiteral("schemaEmitter") } })
                    .value(QStringLiteral("structuredContent"))
                    .toObject();
    ASSERT_TRUE(trace.contains(QStringLiteral("trace")));
    object->poke();
    ASSERT_TRUE(waitUntil([&] { return categoryCount(QStringLiteral("trace")) > 1; }));
    client.callTool(QStringLiteral("signal_trace_stop"),
                    { { QStringLiteral("trace"), trace.value(QStringLiteral("trace")) } });
    ASSERT_TRUE(waitUntil([&] { return categoryCount(QStringLiteral("trace_end")) > 0; }));

    // The slots each signal ran (design 0103): a direct slot, a queued function inside which
    // an untraced object emits (followed), and ties made uncertain by a new connection.
    if (Detail::signalSpyCallbackSet()) {
        const auto receiver = std::make_unique<TestObject>(QCoreApplication::instance(),
                                                           QStringLiteral("schemaReceiver"));
        const auto other = std::make_unique<TestObject>(QCoreApplication::instance(),
                                                        QStringLiteral("schemaOther"));
        QObject::connect(object.get(), SIGNAL(nudged(int)), receiver.get(), SLOT(poke()));
        QObject::connect(
                object.get(), &TestObject::nudged, receiver.get(),
                [&other](int) { Q_EMIT other->poked(); }, Qt::QueuedConnection);
        const QJsonObject slotTrace =
                client.callTool(QStringLiteral("signal_trace_start"),
                                { { QStringLiteral("object"), QStringLiteral("schemaEmitter") },
                                  { QStringLiteral("slots"), true } })
                        .value(QStringLiteral("structuredContent"))
                        .toObject();
        Q_EMIT object->nudged(1);
        QObject::connect(
                object.get(), &TestObject::nudged, receiver.get(), [](int) { },
                Qt::QueuedConnection);
        Q_EMIT object->nudged(2);
        spin(20);
        client.callTool(QStringLiteral("signal_trace_stop"),
                        { { QStringLiteral("trace"), slotTrace.value(QStringLiteral("trace")) } });
        ASSERT_TRUE(waitUntil([&] { return categoryCount(QStringLiteral("trace_end")) > 1; }));

        // A watch's deliveries, past the limit of 100 per slot: said once, with a note.
        ASSERT_FALSE(
                client.callTool(QStringLiteral("signal_watch"),
                                { { QStringLiteral("object"), QStringLiteral("schemaEmitter") },
                                  { QStringLiteral("signal"), QStringLiteral("poked") },
                                  { QStringLiteral("slots"), true } })
                        .value(QStringLiteral("isError"))
                        .toBool());
        QObject::connect(object.get(), SIGNAL(poked()), receiver.get(), SLOT(poke()));
        for (int i = 0; i < 101; ++i)
            object->poke();
        ASSERT_TRUE(waitUntil([&] { return categoryCount(QStringLiteral("delivery")) > 100; }));
        client.callTool(QStringLiteral("signal_unwatch"), { { QStringLiteral("all"), true } });
    }

    QList<Event> all = snapshot(events, mutex);
    // An event as event_read gives it with its call stack (design 0150).
    const QJsonArray read =
            client.callTool(QStringLiteral("event_read"),
                            { { QStringLiteral("stacks"), true },
                              { QStringLiteral("contains"), QStringLiteral("pinged") } })
                    .value(QStringLiteral("structuredContent"))
                    .toObject()
                    .value(QStringLiteral("events"))
                    .toArray();
    for (const auto &value : read) {
        Event event;
        event.data = value.toObject().value(QStringLiteral("data")).toObject();
        all << event;
    }
    expectMatch(source, all);
    const QSet<QString> fields = fieldsOf(all);
    const QJsonObject properties =
            Detail::eventDataSchema(source).value(QStringLiteral("properties")).toObject();
    for (const QString &field : properties.keys()) {
        // Only what is watched for its visibility has it: the GUI tests' part of the schema.
        if (field != QLatin1StringView("through")) {
            EXPECT_TRUE(fields.contains(field)) << field.toStdString();
        }
    }
}
