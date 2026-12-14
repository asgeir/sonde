// Event sources, the Qt log source, and the event_read / event_wait tools.

#include <sonde/eventsource.h>
#include <sonde/logeventsource.h>
#include <sonde/log.h>
#include <sonde/server.h>

#include "log_p.h"
#include "marks_p.h"
#include "testsupport.h"

#include <QtCore/QJsonDocument>
#include <QtCore/QLoggingCategory>
#include <QtCore/QMutex>
#include <QtCore/QPointer>
#include <QtCore/QThread>

#include <gtest/gtest.h>

#include <thread>

using namespace Sonde;
using namespace SondeTest;

Q_LOGGING_CATEGORY(lcTest, "sonde.test")
// Off below warning, like Qt's own diagnostic categories: captured by Sonde only.
Q_LOGGING_CATEGORY(lcCaptured, "sonde.test.captured", QtWarningMsg)
// Captured too, but the application's rules turn on its info messages.
Q_LOGGING_CATEGORY(lcCapturedShown, "sonde.test.captured.shown", QtWarningMsg)

namespace {

/// @brief Fixture with a server, one custom event source and a connected client.
class EventsTest : public ::testing::Test
{
protected:
    /// @brief Starts the server, adds the source and connects the client.
    void SetUp() override
    {
        name = uniqueName(QStringLiteral("events"));
        ASSERT_TRUE(server.listenLocal(name));
        source = new EventSource(QStringLiteral("net"), QStringLiteral("network traffic"));
        server.addEventSource(source);
        client = std::make_unique<LocalClient>(name);
        client->initialize();
    }

    /// @brief Calls event_read with the given arguments.
    QJsonObject read(const QJsonObject &args = { })
    {
        return client->callTool(QStringLiteral("event_read"), args);
    }

    Server server; ///< Server under test.
    QString name; ///< Local socket name.
    QPointer<EventSource> source; ///< The "net" source (owned by the server).
    std::unique_ptr<LocalClient> client; ///< Initialized client.
};

} // namespace

TEST_F(EventsTest, SourceIsOwnedAndToolsRegistered)
{
    EXPECT_EQ(source->parent(), &server);
    EXPECT_EQ(source->name(), QStringLiteral("net"));
    EXPECT_EQ(source->description(), QStringLiteral("network traffic"));
    EXPECT_TRUE(server.hasTool(QStringLiteral("event_read")));
    EXPECT_TRUE(server.hasTool(QStringLiteral("event_wait")));
    EXPECT_EQ(server.eventSources(), QList<EventSource *>{ source.data() });
    server.addEventSource(source); // adding twice is a no-op
    EXPECT_EQ(server.eventSources().size(), 1);
}

TEST_F(EventsTest, InstructionsExplainTheLogOnce)
{
    // Design 0072: the first event source brings the paragraph, a second doesn't repeat it.
    const QString paragraph = QStringLiteral("Events go to one numbered log");
    EXPECT_EQ(server.instructions().count(paragraph), 1);
    server.addEventSource(new EventSource(QStringLiteral("disk"), QStringLiteral("disk use")));
    EXPECT_EQ(server.instructions().count(paragraph), 1);
}

TEST_F(EventsTest, ReadNewestAndFilters)
{
    source->emitEvent(LogLevel::Debug, QStringLiteral("connecting"), QStringLiteral("tcp"));
    source->emitEvent(LogLevel::Warning, QStringLiteral("slow response"), QStringLiteral("http"),
                      { { QStringLiteral("ms"), 900 } });
    source->emitEvent(LogLevel::Error, QStringLiteral("timeout"), QStringLiteral("http"));

    QJsonObject r = read();
    EXPECT_EQ(r.value(QStringLiteral("structuredContent"))
                      .toObject()
                      .value(QStringLiteral("count"))
                      .toInt(),
              3);
    EXPECT_EQ(r.value(QStringLiteral("structuredContent"))
                      .toObject()
                      .value(QStringLiteral("lastSequence"))
                      .toInt(),
              3);
    EXPECT_TRUE(resultText(r).contains(QStringLiteral("{\"ms\":900}")));

    EXPECT_EQ(read({ { QStringLiteral("minLevel"), QStringLiteral("warning") } })
                      .value(QStringLiteral("structuredContent"))
                      .toObject()
                      .value(QStringLiteral("count"))
                      .toInt(),
              2);
    EXPECT_EQ(read({ { QStringLiteral("contains"), QStringLiteral("TCP") } })
                      .value(QStringLiteral("structuredContent"))
                      .toObject()
                      .value(QStringLiteral("count"))
                      .toInt(),
              1);
    EXPECT_EQ(read({ { QStringLiteral("regex"), QStringLiteral("^time") } })
                      .value(QStringLiteral("structuredContent"))
                      .toObject()
                      .value(QStringLiteral("count"))
                      .toInt(),
              1);
    EXPECT_EQ(read({ { QStringLiteral("regex"), QStringLiteral("^htt") } })
                      .value(QStringLiteral("structuredContent"))
                      .toObject()
                      .value(QStringLiteral("count"))
                      .toInt(),
              2);
    EXPECT_EQ(read({ { QStringLiteral("sources"), QJsonArray{ QStringLiteral("net") } } })
                      .value(QStringLiteral("structuredContent"))
                      .toObject()
                      .value(QStringLiteral("count"))
                      .toInt(),
              3);
    EXPECT_TRUE(read({ { QStringLiteral("minLevel"), QStringLiteral("loud") } })
                        .value(QStringLiteral("isError"))
                        .toBool());
    EXPECT_TRUE(read({ { QStringLiteral("regex"), QStringLiteral("(") } })
                        .value(QStringLiteral("isError"))
                        .toBool());

    // Newest-first limit reports omitted older matches.
    r = read({ { QStringLiteral("limit"), 2 } });
    EXPECT_TRUE(resultText(r).contains(QStringLiteral("older matches omitted")));
    EXPECT_TRUE(resultText(r).contains(QStringLiteral("timeout")));
    EXPECT_FALSE(resultText(r).contains(QStringLiteral("connecting")));
}

TEST_F(EventsTest, TailWithSinceSequence)
{
    for (int i = 0; i < 5; ++i)
        source->emitEvent(LogLevel::Info, QStringLiteral("e%1").arg(i));
    QJsonObject r =
            read({ { QStringLiteral("sinceSequence"), 1 }, { QStringLiteral("limit"), 2 } });
    QJsonObject sc = r.value(QStringLiteral("structuredContent")).toObject();
    EXPECT_EQ(sc.value(QStringLiteral("count")).toInt(), 2);
    EXPECT_TRUE(sc.value(QStringLiteral("more")).toBool());
    EXPECT_EQ(sc.value(QStringLiteral("lastSequence")).toInt(), 3);
    EXPECT_TRUE(resultText(r).contains(QStringLiteral("sinceSequence=3")));

    r = read({ { QStringLiteral("sinceSequence"), 5 } });
    sc = r.value(QStringLiteral("structuredContent")).toObject();
    EXPECT_EQ(sc.value(QStringLiteral("count")).toInt(), 0);
    EXPECT_EQ(sc.value(QStringLiteral("lastSequence")).toInt(), 5);
}

TEST_F(EventsTest, EmptyBufferRead)
{
    const QJsonObject sc = read().value(QStringLiteral("structuredContent")).toObject();
    EXPECT_EQ(sc.value(QStringLiteral("count")).toInt(), 0);
    EXPECT_EQ(sc.value(QStringLiteral("lastSequence")).toInt(), 0);
}

TEST_F(EventsTest, LimitZeroGivesOnlyWhereTheBufferIs)
{
    // Design 0083: no events, the buffer's newest sequence whatever the filter, and whether
    // any buffered event matches.
    const auto content = [](const QJsonObject &r) {
        return r.value(QStringLiteral("structuredContent")).toObject();
    };
    QJsonObject r = content(read({ { QStringLiteral("limit"), 0 } }));
    EXPECT_EQ(r.value(QStringLiteral("count")).toInt(), 0);
    EXPECT_EQ(r.value(QStringLiteral("lastSequence")).toInt(), 0);
    EXPECT_FALSE(r.value(QStringLiteral("more")).toBool());

    source->emitEvent(LogLevel::Warning, QStringLiteral("slow"), QStringLiteral("http"));
    source->emitEvent(LogLevel::Info, QStringLiteral("connected"), QStringLiteral("tcp"));
    r = content(read({ { QStringLiteral("limit"), 0 } }));
    EXPECT_EQ(r.value(QStringLiteral("count")).toInt(), 0);
    EXPECT_TRUE(r.value(QStringLiteral("events")).toArray().isEmpty());
    EXPECT_EQ(r.value(QStringLiteral("lastSequence")).toInt(), 2);
    EXPECT_TRUE(r.value(QStringLiteral("more")).toBool());

    // A filter that matches only the older event still gives the newest sequence.
    r = content(read({ { QStringLiteral("limit"), 0 },
                       { QStringLiteral("minLevel"), QStringLiteral("warning") } }));
    EXPECT_EQ(r.value(QStringLiteral("lastSequence")).toInt(), 2);
    EXPECT_TRUE(r.value(QStringLiteral("more")).toBool());
    r = content(read({ { QStringLiteral("limit"), 0 },
                       { QStringLiteral("minLevel"), QStringLiteral("error") } }));
    EXPECT_EQ(r.value(QStringLiteral("lastSequence")).toInt(), 2);
    EXPECT_FALSE(r.value(QStringLiteral("more")).toBool());

    const QJsonObject negative = read({ { QStringLiteral("limit"), -1 } });
    EXPECT_TRUE(negative.value(QStringLiteral("isError")).toBool());
    EXPECT_TRUE(resultText(negative).contains(QStringLiteral("from 0")));
}

TEST_F(EventsTest, NamesFromBeforeTheRenameAreUnknown)
{
    // Design 0027: the names before 0.5 were accepted in 0.5 only.
    const QJsonObject r =
            client->request(QStringLiteral("tools/call"),
                            { { QStringLiteral("name"), QStringLiteral("events_read") } });
    EXPECT_TRUE(r.contains(QStringLiteral("error")));
    EXPECT_FALSE(server.hasTool(QStringLiteral("events_read")));
}

TEST_F(EventsTest, CapacityTrimsOldEvents)
{
    server.setEventBufferCapacity(3);
    EXPECT_EQ(server.eventBufferCapacity(), 3);
    for (int i = 0; i < 6; ++i)
        source->emitEvent(LogLevel::Info, QStringLiteral("e%1").arg(i));
    const QString text = resultText(read());
    EXPECT_TRUE(text.contains(QStringLiteral("#4..#6")));
    EXPECT_FALSE(text.contains(QStringLiteral(": e2")));
    server.setEventBufferCapacity(1);
    EXPECT_TRUE(resultText(read()).contains(QStringLiteral("#6..#6")));
    server.setEventBufferCapacity(0);
    EXPECT_EQ(server.eventBufferCapacity(), 1);
}

TEST_F(EventsTest, WaitReturnsExistingMatch)
{
    source->emitEvent(LogLevel::Info, QStringLiteral("ready"));
    const QJsonObject r =
            client->callTool(QStringLiteral("event_wait"),
                             { { QStringLiteral("sinceSequence"), 0 },
                               { QStringLiteral("contains"), QStringLiteral("ready") } });
    EXPECT_TRUE(r.value(QStringLiteral("structuredContent"))
                        .toObject()
                        .value(QStringLiteral("matched"))
                        .toBool());
}

TEST_F(EventsTest, WaitForFutureEvent)
{
    source->emitEvent(LogLevel::Info, QStringLiteral("old ready"));
    const int id = client->sendRequest(
            QStringLiteral("tools/call"),
            { { QStringLiteral("name"), QStringLiteral("event_wait") },
              { QStringLiteral("arguments"),
                QJsonObject{ { QStringLiteral("contains"), QStringLiteral("ready") },
                             { QStringLiteral("timeoutMs"), 3000 } } } });
    spin(50);
    source->emitEvent(LogLevel::Info, QStringLiteral("unrelated"));
    source->emitEvent(LogLevel::Info, QStringLiteral("now ready"));
    const QJsonObject r = client->waitForResponse(id).value(QStringLiteral("result")).toObject();
    EXPECT_TRUE(r.value(QStringLiteral("structuredContent"))
                        .toObject()
                        .value(QStringLiteral("matched"))
                        .toBool());
    EXPECT_TRUE(resultText(r).contains(QStringLiteral("now ready")));
    EXPECT_FALSE(resultText(r).contains(QStringLiteral("old ready")));
}

TEST_F(EventsTest, WaitTimesOut)
{
    const QJsonObject r =
            client->callTool(QStringLiteral("event_wait"),
                             { { QStringLiteral("contains"), QStringLiteral("never") },
                               { QStringLiteral("timeoutMs"), 50 } });
    EXPECT_FALSE(r.value(QStringLiteral("structuredContent"))
                         .toObject()
                         .value(QStringLiteral("matched"))
                         .toBool());
    EXPECT_TRUE(resultText(r).contains(QStringLiteral("Timed out")));
    EXPECT_TRUE(client->callTool(QStringLiteral("event_wait"),
                                 { { QStringLiteral("regex"), QStringLiteral("[") } })
                        .value(QStringLiteral("isError"))
                        .toBool());
}

TEST_F(EventsTest, CancelledWaitIsRemoved)
{
    const int id =
            client->sendRequest(QStringLiteral("tools/call"),
                                { { QStringLiteral("name"), QStringLiteral("event_wait") },
                                  { QStringLiteral("arguments"),
                                    QJsonObject{ { QStringLiteral("timeoutMs"), 5000 } } } });
    spin(50);
    client->notify(QStringLiteral("notifications/cancelled"),
                   { { QStringLiteral("requestId"), id } });
    spin(50);
    source->emitEvent(LogLevel::Info, QStringLiteral("after cancel"));
    EXPECT_TRUE(client->waitForResponse(id, 200).isEmpty());
}

TEST_F(EventsTest, WaiterWhoseClientLeftIsDiscarded)
{
    {
        LocalClient other(name);
        other.initialize();
        other.sendRequest(QStringLiteral("tools/call"),
                          { { QStringLiteral("name"), QStringLiteral("event_wait") },
                            { QStringLiteral("arguments"),
                              QJsonObject{ { QStringLiteral("timeoutMs"), 5000 } } } });
        spin(50);
    }
    spin(50);
    source->emitEvent(LogLevel::Info, QStringLiteral("x"));
    EXPECT_EQ(read().value(QStringLiteral("structuredContent"))
                      .toObject()
                      .value(QStringLiteral("count"))
                      .toInt(),
              1);
}

TEST_F(EventsTest, LogNotificationsAndResource)
{
    client->request(QStringLiteral("logging/setLevel"),
                    { { QStringLiteral("level"), QStringLiteral("debug") } });
    client->request(QStringLiteral("resources/subscribe"),
                    { { QStringLiteral("uri"), QStringLiteral("events://net") } });
    const qsizetype from = client->notifications().size();
    source->emitEvent(LogLevel::Notice, QStringLiteral("hello"));
    ASSERT_TRUE(client->waitForNotification(QStringLiteral("notifications/message"), 2000, from));
    EXPECT_TRUE(client->waitForNotification(QStringLiteral("notifications/resources/updated"), 2000,
                                            from));

    const QString text =
            client->request(QStringLiteral("resources/read"),
                            { { QStringLiteral("uri"), QStringLiteral("events://net") } })
                    .value(QStringLiteral("result"))
                    .toObject()
                    .value(QStringLiteral("contents"))
                    .toArray()
                    .at(0)
                    .toObject()
                    .value(QStringLiteral("text"))
                    .toString();
    EXPECT_TRUE(text.contains(QStringLiteral("hello")));
}

TEST_F(EventsTest, EventsFromOtherThreads)
{
    EventSource *src = source;
    std::unique_ptr<QThread> thread(QThread::create(
            [src] { src->emitEvent(LogLevel::Info, QStringLiteral("from thread")); }));
    thread->start();
    thread->wait();
    EXPECT_TRUE(
            waitUntil([&] { return resultText(read()).contains(QStringLiteral("from thread")); }));
}

TEST_F(EventsTest, DestroyedSourceIsRemoved)
{
    delete source;
    EXPECT_TRUE(waitUntil([&] { return server.eventSources().isEmpty(); }));
    EXPECT_FALSE(client->request(QStringLiteral("resources/read"),
                                 { { QStringLiteral("uri"), QStringLiteral("events://net") } })
                         .contains(QStringLiteral("result")));
}

TEST(EventSourceDescription, ResourceDescriptionWithoutDescription)
{
    Server s;
    auto *src = new EventSource(QStringLiteral("plain"), { }, &s);
    s.addEventSource(src);
    EXPECT_EQ(src->parent(), &s);
    EXPECT_TRUE(s.hasTool(QStringLiteral("event_read")));
}

// ---------------------------------------------------------------------------

namespace {

/// @brief Messages seen by recordingHandler().
QStringList &forwarded()
{
    static QStringList list;
    return list;
}

/// @brief Message handler that records messages in forwarded().
void recordingHandler(QtMsgType /*unused*/, const QMessageLogContext & /*unused*/,
                      const QString &msg)
{
    forwarded() << msg;
}

} // namespace

TEST(LogEventSource, CapturesAndForwards)
{
    forwarded().clear();
    QtMessageHandler original = qInstallMessageHandler(recordingHandler);
    {
        Server server;
        const QString n = uniqueName(QStringLiteral("log"));
        ASSERT_TRUE(server.listenLocal(n));
        // NOLINTNEXTLINE(clang-analyzer-cplusplus.NewDeleteLeaks): owned by server (QObject parent)
        auto *log = new LogEventSource(&server);
        ASSERT_TRUE(log->isActive());
        server.addEventSource(log);

        const LogEventSource second;
        EXPECT_FALSE(second.isActive());

        qDebug("plain debug");
        qInfo("info");
        qWarning("warn");
        qCritical("crit");
        qCInfo(lcTest) << "categorized";

        std::unique_ptr<QThread> worker(QThread::create([] { qInfo("from worker"); }));
        worker->setObjectName(QStringLiteral("worker"));
        worker->start();
        worker->wait();
        std::unique_ptr<QThread> anon(QThread::create([] { qInfo("from anon"); }));
        anon->start();
        anon->wait();

        LocalClient c(n);
        c.initialize();
        ASSERT_TRUE(waitUntil([&] {
            return c.callToolText(QStringLiteral("event_read"))
                    .contains(QStringLiteral("from anon"));
        }));
        const QString text = c.callToolText(QStringLiteral("event_read"));
        EXPECT_TRUE(text.contains(QStringLiteral("debug log: plain debug")));
        EXPECT_TRUE(text.contains(QStringLiteral("warning log: warn")));
        EXPECT_TRUE(text.contains(QStringLiteral("error log: crit")));
        EXPECT_TRUE(text.contains(QStringLiteral("log[sonde.test]: categorized")));
        EXPECT_TRUE(text.contains(QStringLiteral("\"thread\":\"0x")));
        EXPECT_TRUE(text.contains(QStringLiteral("\"thread\":\"worker\"")));
        EXPECT_TRUE(forwarded().contains(QStringLiteral("warn")));
    }
    // The source restored our handler when it was destroyed.
    forwarded().clear();
    qInfo("after");
    EXPECT_TRUE(forwarded().contains(QStringLiteral("after")));
    qInstallMessageHandler(original);
}

TEST_F(EventsTest, HugeSinceSequenceIsClamped)
{
    source->emitEvent(LogLevel::Info, QStringLiteral("e"));
    const QJsonObject sc = read({ { QStringLiteral("sinceSequence"), 1e30 } })
                                   .value(QStringLiteral("structuredContent"))
                                   .toObject();
    EXPECT_EQ(sc.value(QStringLiteral("count")).toInt(), 0);
    EXPECT_FALSE(sc.value(QStringLiteral("more")).toBool());
}

namespace {

/// @brief Messages seen by laterHandler().
QStringList &laterSeen()
{
    static QStringList list;
    return list;
}

/// @brief The handler that was current before laterHandler() was installed.
QtMessageHandler &laterPrevious()
{
    static QtMessageHandler h = nullptr;
    return h;
}

/// @brief A handler installed after a LogEventSource; records, then chains.
void laterHandler(QtMsgType type, const QMessageLogContext &context, const QString &msg)
{
    laterSeen() << msg;
    if (laterPrevious())
        laterPrevious()(type, context, msg);
}

} // namespace

TEST(LogEventSource, KeepsHandlersInstalledAfterIt)
{
    forwarded().clear();
    laterSeen().clear();
    const QtMessageHandler original = qInstallMessageHandler(recordingHandler);
    {
        auto source = std::make_unique<LogEventSource>();
        ASSERT_TRUE(source->isActive());
        laterPrevious() = qInstallMessageHandler(laterHandler);
        source.reset();
    }
    // The later handler is still installed and still reaches the original one.
    qInfo("after source");
    EXPECT_TRUE(laterSeen().contains(QStringLiteral("after source")));
    EXPECT_TRUE(forwarded().contains(QStringLiteral("after source")));

    // A new source reactivates the handler that is still in the chain, without
    // installing it twice (which would make the chain loop).
    {
        Server server;
        const QString n = uniqueName(QStringLiteral("relog"));
        ASSERT_TRUE(server.listenLocal(n));
        // NOLINTNEXTLINE(clang-analyzer-cplusplus.NewDeleteLeaks): owned by server (QObject parent)
        auto *again = new LogEventSource(&server);
        ASSERT_TRUE(again->isActive());
        server.addEventSource(again);
        qInfo("captured again");
        LocalClient c(n);
        c.initialize();
        EXPECT_TRUE(waitUntil([&] {
            return c.callToolText(QStringLiteral("event_read"))
                    .contains(QStringLiteral("captured again"));
        }));
        EXPECT_EQ(forwarded().count(QStringLiteral("captured again")), 1);
    }
    // Take the later handler off the top, so the source's handler is current
    // again and the next source can remove it properly; reinstalling the
    // original right away would cut it out of the chain behind its back.
    qInstallMessageHandler(laterPrevious());
    {
        const LogEventSource last;
    }
    qInstallMessageHandler(original);
}

TEST(LogEventSource, CapturesCategoriesForItselfOnly)
{
    forwarded().clear();
    const QtMessageHandler original = qInstallMessageHandler(recordingHandler);
    QLoggingCategory::setFilterRules(QStringLiteral("sonde.test.captured.shown.info=true"));
    LogEventSource::captureCategory("sonde.test.captured", QtInfoMsg);
    LogEventSource::captureCategory("sonde.test.captured.shown", QtInfoMsg);
    // Nothing listens yet, so the categories stay as the rules have them.
    EXPECT_FALSE(lcCaptured().isInfoEnabled());
    {
        Server server;
        const QString n = uniqueName(QStringLiteral("capture"));
        ASSERT_TRUE(server.listenLocal(n));
        // NOLINTNEXTLINE(clang-analyzer-cplusplus.NewDeleteLeaks): owned by server (QObject parent)
        auto *log = new LogEventSource(&server);
        ASSERT_TRUE(log->isActive());
        server.addEventSource(log);
        EXPECT_TRUE(lcCaptured().isInfoEnabled());
        EXPECT_FALSE(lcCaptured().isDebugEnabled()); // below the level asked for

        qCInfo(lcCaptured) << "for Sonde only";
        qCInfo(lcCapturedShown) << "for both";
        qCWarning(lcCaptured) << "a warning the rules allow";

        LocalClient c(n);
        c.initialize();
        const bool seen = waitUntil([&] {
            return c.callToolText(QStringLiteral("event_read"))
                    .contains(QStringLiteral("a warning the rules allow"));
        });
        const QString text = c.callToolText(QStringLiteral("event_read"));
        ASSERT_TRUE(seen) << text.toStdString();
        EXPECT_TRUE(text.contains(QStringLiteral("for Sonde only")));
        EXPECT_TRUE(text.contains(QStringLiteral("for both")));
        EXPECT_FALSE(forwarded().contains(QStringLiteral("for Sonde only")));
        EXPECT_TRUE(forwarded().contains(QStringLiteral("for both")));
        EXPECT_TRUE(forwarded().contains(QStringLiteral("a warning the rules allow")));
    }
    // With no source listening, the category is the application's again.
    EXPECT_FALSE(lcCaptured().isInfoEnabled());
    EXPECT_TRUE(lcCapturedShown().isInfoEnabled());
    QLoggingCategory::setFilterRules(QString());
    qInstallMessageHandler(original);
}

TEST(LogEventSource, ReadsSondeLogFromAnyThreadAndFromBeforeItStarted)
{
    (void)Detail::takeLogLines(); // what other tests left
    Sonde::log(LogLevel::Info, "early", "before the server");
    // More than the queue keeps, with nothing reading it yet: the last 5 are dropped.
    for (int i = 0; i < 1004; ++i)
        Sonde::log(LogLevel::Debug, "flood", "line");
    // What the source emits, from any thread, in a receiver connected below. Declared before
    // the server, so they outlive the source: a line logged while it is destroyed still
    // reaches the receiver.
    QStringList seen;
    QMutex seenMutex;
    Server server;
    server.setEventBufferCapacity(2000);
    const QString n = uniqueName(QStringLiteral("sondelog"));
    ASSERT_TRUE(server.listenLocal(n));
    // NOLINTNEXTLINE(clang-analyzer-cplusplus.NewDeleteLeaks): owned by server (QObject parent)
    auto *source = new LogEventSource(&server);
    server.addEventSource(source);

    LocalClient c(n);
    c.initialize();
    // The one event whose message or category contains @p text, or an empty object.
    const auto event = [&c](const QString &text) {
        const QJsonArray found =
                c.callToolWithMeta(
                         QStringLiteral("event_read"),
                         { { QStringLiteral("sources"), QJsonArray{ QStringLiteral("log") } },
                           { QStringLiteral("contains"), text } },
                         { { QStringLiteral("sonde/structured"), true } })
                        .value(QStringLiteral("structuredContent"))
                        .toObject()
                        .value(QStringLiteral("events"))
                        .toArray();
        return found.size() == 1 ? found.first().toObject() : QJsonObject();
    };
    // Kept from before the source: read at its first turn of the loop.
    ASSERT_TRUE(waitUntil([&] { return !event(QStringLiteral("before the server")).isEmpty(); }));
    EXPECT_EQ(
            event(QStringLiteral("before the server")).value(QStringLiteral("category")).toString(),
            QStringLiteral("early"));

    // From a thread that isn't Qt's, with its name; it says how many were dropped before it.
    std::thread worker([] {
        Detail::setMarkThreadName("logger");
        Sonde::log(LogLevel::Warning, "orders.db", "pool exhausted");
    });
    worker.join();
    ASSERT_TRUE(waitUntil([&] { return !event(QStringLiteral("pool exhausted")).isEmpty(); }));
    const QJsonObject pool = event(QStringLiteral("pool exhausted"));
    EXPECT_EQ(pool.value(QStringLiteral("level")).toString(), QStringLiteral("warning"))
            << QJsonDocument(pool).toJson().toStdString();
    EXPECT_EQ(pool.value(QStringLiteral("category")).toString(), QStringLiteral("orders.db"));
    const QJsonObject data = pool.value(QStringLiteral("data")).toObject();
    EXPECT_EQ(data.value(QStringLiteral("thread")).toString(), QStringLiteral("logger"));
    EXPECT_EQ(data.value(QStringLiteral("dropped")).toInt(), 5);

    // While the source's thread doesn't turn its loop (as a stalled main thread doesn't), a
    // line from another thread still reaches the server, as a qWarning() from there does.
    QObject::connect(
            source, &EventSource::eventOccurred, source,
            [&seen, &seenMutex](const Event &e) {
                const QMutexLocker lock(&seenMutex);
                seen << e.message;
            },
            Qt::DirectConnection);
    std::thread blocked([] { Sonde::log(LogLevel::Error, "orders.db", "while main is busy"); });
    blocked.join(); // no event is processed here
    {
        const QMutexLocker lock(&seenMutex);
        EXPECT_TRUE(seen.contains(QStringLiteral("while main is busy")))
                << seen.join(u'|').toStdString();
    }
}
