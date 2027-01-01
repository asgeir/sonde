// Asynchronous tool calls: completion, progress, cancellation and lifetime.

#include <sonde/server.h>

#include "server_p.h"

#include "testsupport.h"

#include <QtCore/QJsonDocument>
#include <QtCore/QPointer>
#include <QtCore/QTimer>

#include <atomic>
#include <thread>

#include <gtest/gtest.h>

using namespace Sonde;
using namespace SondeTest;

namespace {

/// @brief Fixture with a server whose "async" tool stores its call for the test to drive.
class ToolCallTest : public ::testing::Test
{
protected:
    /// @brief Starts the server and registers the capturing tool.
    void SetUp() override
    {
        name = uniqueName(QStringLiteral("toolcall"));
        ASSERT_TRUE(server.listenLocal(name));
        ToolDefinition def;
        def.name = QStringLiteral("async");
        server.addAsyncTool(def, [this](const ToolCall &call) { pending = call; });
    }

    /// @brief Builds tools/call params, optionally requesting progress.
    static QJsonObject callParams(const QJsonValue &progressToken = { })
    {
        QJsonObject p{ { QStringLiteral("name"), QStringLiteral("async") },
                       { QStringLiteral("arguments"), QJsonObject{ { QStringLiteral("k"), 1 } } } };
        if (!progressToken.isUndefined()) {
            p.insert(QStringLiteral("_meta"),
                     QJsonObject{ { QStringLiteral("progressToken"), progressToken } });
        }
        return p;
    }

    Server server; ///< Server under test.
    QString name; ///< Local socket name.
    ToolCall pending; ///< The last call made to the "async" tool.
};

} // namespace

TEST(ToolCallHandle, DefaultConstructedIsInert)
{
    const ToolCall call;
    EXPECT_FALSE(call.isValid());
    EXPECT_TRUE(call.isFinished());
    EXPECT_FALSE(call.isCancelled());
    EXPECT_TRUE(call.toolName().isEmpty());
    EXPECT_TRUE(call.arguments().isEmpty());
    EXPECT_TRUE(call.sessionId().isEmpty());
    EXPECT_EQ(call.context(), nullptr);
    call.finish(ToolResult::text(QStringLiteral("x")));
    call.reportProgress(1);
    call.onCancelled([] { });
}

TEST_F(ToolCallTest, FinishesLaterWithProgress)
{
    LocalClient c(name);
    c.initialize();
    const int id = c.sendRequest(QStringLiteral("tools/call"), callParams(QStringLiteral("tok")));
    ASSERT_TRUE(waitUntil([&] { return pending.isValid(); }));

    EXPECT_EQ(pending.toolName(), QStringLiteral("async"));
    EXPECT_EQ(pending.arguments().value(QStringLiteral("k")).toInt(), 1);
    EXPECT_FALSE(pending.sessionId().isEmpty());
    EXPECT_FALSE(pending.isFinished());
    ASSERT_NE(pending.context(), nullptr);
    QPointer<QObject> context = pending.context();

    pending.reportProgress(1, 2, QStringLiteral("half"));
    pending.reportProgress(2);
    // Both, in the order reported: the second may arrive after the first is seen.
    const auto progress = [&] {
        QList<QJsonObject> out;
        for (const QJsonObject &n : c.notifications()) {
            if (n.value(QStringLiteral("method")).toString()
                == QLatin1String("notifications/progress"))
                out.append(n.value(QStringLiteral("params")).toObject());
        }
        return out;
    };
    ASSERT_TRUE(waitUntil([&] { return progress().size() >= 2; }));
    ASSERT_EQ(progress().size(), 2);
    const QJsonObject first = progress().at(0);
    const QJsonObject p = progress().at(1);
    EXPECT_EQ(first.value(QStringLiteral("progressToken")).toString(), QStringLiteral("tok"));
    EXPECT_EQ(first.value(QStringLiteral("total")).toDouble(), 2);
    EXPECT_EQ(first.value(QStringLiteral("message")).toString(), QStringLiteral("half"));
    EXPECT_FALSE(p.contains(QStringLiteral("total")));

    pending.finish(ToolResult::text(QStringLiteral("done")));
    pending.finish(ToolResult::text(QStringLiteral("again"))); // ignored
    EXPECT_TRUE(pending.isFinished());
    const QJsonObject r = c.waitForResponse(id);
    EXPECT_EQ(resultText(r.value(QStringLiteral("result")).toObject()), QStringLiteral("done"));
    EXPECT_TRUE(waitUntil([&] { return context.isNull(); }));

    pending.reportProgress(3); // after finish: no-op
}

TEST_F(ToolCallTest, ProgressWithoutTokenIsDropped)
{
    LocalClient c(name);
    c.initialize();
    const int id = c.sendRequest(QStringLiteral("tools/call"), callParams());
    ASSERT_TRUE(waitUntil([&] { return pending.isValid(); }));
    const qsizetype from = c.notifications().size();
    pending.reportProgress(1);
    EXPECT_FALSE(c.waitForNotification(QStringLiteral("notifications/progress"), 200, from));
    pending.fail(QStringLiteral("nope"));
    EXPECT_TRUE(c.waitForResponse(id)
                        .value(QStringLiteral("result"))
                        .toObject()
                        .value(QStringLiteral("isError"))
                        .toBool());
}

TEST_F(ToolCallTest, DroppingTheLastHandleAnswersWithAnError)
{
    LocalClient c(name);
    c.initialize();
    const int id = c.sendRequest(QStringLiteral("tools/call"), callParams());
    ASSERT_TRUE(waitUntil([&] { return pending.isValid(); }));
    pending = ToolCall();
    const QJsonObject r = c.waitForResponse(id).value(QStringLiteral("result")).toObject();
    EXPECT_TRUE(r.value(QStringLiteral("isError")).toBool());
    EXPECT_TRUE(resultText(r).contains(QStringLiteral("did not produce a result")));
}

// Ctrl+Q through input_keys in Kate: the application left its event loop and dropped the
// call. That is an outcome, not an internal error.
TEST_F(ToolCallTest, DroppingACallAfterTheApplicationQuitSaysSo)
{
    LocalClient c(name);
    c.initialize();
    const int id = c.sendRequest(QStringLiteral("tools/call"), callParams());
    ASSERT_TRUE(waitUntil([&] { return pending.isValid(); }));
    // exec() returns at the quit and emits aboutToQuit, as an application's main() does.
    QTimer::singleShot(0, QCoreApplication::instance(), &QCoreApplication::quit);
    QCoreApplication::exec();
    pending = ToolCall();
    const QJsonObject r = c.waitForResponse(id).value(QStringLiteral("result")).toObject();
    EXPECT_FALSE(r.value(QStringLiteral("isError")).toBool());
    EXPECT_TRUE(resultText(r).contains(QStringLiteral("The application quit before")));
}

// A server on main()'s stack closes while the call is still open: it answers it the same
// way before its transports go, rather than cancelling it with no answer.
TEST_F(ToolCallTest, AServerClosedAfterAQuitAnswersItsOpenCalls)
{
    LocalClient c(name);
    c.initialize();
    const int id = c.sendRequest(QStringLiteral("tools/call"), callParams());
    ASSERT_TRUE(waitUntil([&] { return pending.isValid(); }));
    QTimer::singleShot(0, QCoreApplication::instance(), &QCoreApplication::quit);
    QCoreApplication::exec();
    server.close();
    const QJsonObject r = c.waitForResponse(id).value(QStringLiteral("result")).toObject();
    EXPECT_FALSE(r.value(QStringLiteral("isError")).toBool());
    EXPECT_TRUE(resultText(r).contains(QStringLiteral("The application quit before")))
            << resultText(r).toStdString();
}

TEST_F(ToolCallTest, ClientCancellationSuppressesResponse)
{
    LocalClient c(name);
    c.initialize();
    const int id = c.sendRequest(QStringLiteral("tools/call"), callParams());
    ASSERT_TRUE(waitUntil([&] { return pending.isValid(); }));
    int cancelled = 0;
    pending.onCancelled([&] { ++cancelled; });

    c.notify(QStringLiteral("notifications/cancelled"), { { QStringLiteral("requestId"), id } });
    // With SONDE_THREADED=1 the call is marked cancelled on the worker thread, and the
    // handler is posted to this one: wait for the handler, not only the flag.
    ASSERT_TRUE(waitUntil([&] { return cancelled == 1; }));
    EXPECT_TRUE(pending.isCancelled());
    EXPECT_TRUE(pending.isFinished());
    EXPECT_TRUE(c.waitForResponse(id, 300).isEmpty());

    pending.onCancelled([&] { ++cancelled; }); // after finish: ignored
    EXPECT_EQ(cancelled, 1);

    // Cancelling an unknown request is harmless.
    c.notify(QStringLiteral("notifications/cancelled"), { { QStringLiteral("requestId"), 12345 } });
    EXPECT_TRUE(c.request(QStringLiteral("ping")).contains(QStringLiteral("result")));
}

TEST_F(ToolCallTest, DisconnectCancelsInFlightCalls)
{
    bool cancelled = false;
    {
        LocalClient c(name);
        c.initialize();
        c.sendRequest(QStringLiteral("tools/call"), callParams());
        ASSERT_TRUE(waitUntil([&] { return pending.isValid(); }));
        pending.onCancelled([&] { cancelled = true; });
    }
    EXPECT_TRUE(waitUntil([&] { return cancelled; }));
    EXPECT_TRUE(pending.isCancelled());
    pending.reportProgress(1); // session gone: no-op
}

TEST_F(ToolCallTest, ServerDestroyedBeforeCallFinishes)
{
    auto s = std::make_unique<Server>();
    const QString n = uniqueName(QStringLiteral("gone"));
    ASSERT_TRUE(s->listenLocal(n));
    ToolCall held;
    ToolDefinition def;
    def.name = QStringLiteral("hold");
    s->addAsyncTool(def, [&](const ToolCall &call) { held = call; });
    LocalClient c(n);
    c.initialize();
    c.sendRequest(QStringLiteral("tools/call"),
                  { { QStringLiteral("name"), QStringLiteral("hold") } });
    ASSERT_TRUE(waitUntil([&] { return held.isValid(); }));
    s.reset();
    EXPECT_TRUE(held.isFinished());
    held.finish(ToolResult::text(QStringLiteral("late")));
    held.reportProgress(1);
}

// --- finishing from other threads (design: docs/design/0015-threaded-transport.md, phase 1) ---

TEST_F(ToolCallTest, ProgressAndFinishFromAnotherThread)
{
    LocalClient c(name);
    c.initialize();
    const int id = c.sendRequest(QStringLiteral("tools/call"), callParams(QStringLiteral("tok")));
    ASSERT_TRUE(waitUntil([&] { return pending.isValid(); }));
    const QPointer<QObject> context = pending.context();

    std::thread worker([call = pending] {
        call.reportProgress(1, 2, QStringLiteral("from a worker"));
        call.finish(ToolResult::text(QStringLiteral("finished on a worker")));
    });
    worker.join();
    EXPECT_TRUE(pending.isFinished());

    // The reply and the notification are delivered on the server's thread.
    const QJsonObject r = c.waitForResponse(id);
    EXPECT_EQ(resultText(r.value(QStringLiteral("result")).toObject()),
              QStringLiteral("finished on a worker"));
    ASSERT_TRUE(c.waitForNotification(QStringLiteral("notifications/progress")));
    EXPECT_EQ(c.notifications()
                      .constLast()
                      .value(QStringLiteral("params"))
                      .toObject()
                      .value(QStringLiteral("message")),
              QStringLiteral("from a worker"));
    EXPECT_TRUE(waitUntil([&] { return context.isNull(); }));
    // The session forgot the call: a ping still works and nothing is left in flight.
    EXPECT_TRUE(c.request(QStringLiteral("ping")).contains(QStringLiteral("result")));
}

TEST_F(ToolCallTest, CancelHandlersRegisteredFromAnotherThread)
{
    LocalClient c(name);
    c.initialize();
    const int id = c.sendRequest(QStringLiteral("tools/call"), callParams());
    ASSERT_TRUE(waitUntil([&] { return pending.isValid(); }));
    std::atomic<int> cancelled = 0;
    std::thread worker(
            [call = pending, &cancelled] { call.onCancelled([&cancelled] { ++cancelled; }); });
    worker.join();
    c.notify(QStringLiteral("notifications/cancelled"), { { QStringLiteral("requestId"), id } });
    EXPECT_TRUE(waitUntil([&] { return cancelled == 1; }));
}

TEST_F(ToolCallTest, FinishRacingCancelGivesAtMostOneOutcome)
{
    LocalClient c(name);
    c.initialize();
    for (int i = 0; i < 40; ++i) {
        pending = ToolCall();
        const int id = c.sendRequest(QStringLiteral("tools/call"), callParams());
        ASSERT_TRUE(waitUntil([&] { return pending.isValid(); }));
        // The worker finishes while the cancellation is on its way to the server's thread.
        c.notify(QStringLiteral("notifications/cancelled"),
                 { { QStringLiteral("requestId"), id } });
        std::thread worker(
                [call = pending] { call.finish(ToolResult::text(QStringLiteral("raced"))); });
        spin(5);
        worker.join();
        ASSERT_TRUE(waitUntil([&] { return pending.isFinished(); }));
    }
    // Whatever won each race, the server is still healthy.
    EXPECT_TRUE(c.request(QStringLiteral("ping")).contains(QStringLiteral("result")));
}

TEST_F(ToolCallTest, FinishFromAnotherThreadAfterTheServerIsGone)
{
    auto s = std::make_unique<Server>();
    const QString n = uniqueName(QStringLiteral("gonethread"));
    ASSERT_TRUE(s->listenLocal(n));
    ToolCall held;
    ToolDefinition def;
    def.name = QStringLiteral("hold");
    s->addAsyncTool(def, [&](const ToolCall &call) { held = call; });
    LocalClient c(n);
    c.initialize();
    c.sendRequest(QStringLiteral("tools/call"),
                  { { QStringLiteral("name"), QStringLiteral("hold") } });
    ASSERT_TRUE(waitUntil([&] { return held.isValid(); }));
    s.reset();
    std::thread worker([call = held] {
        call.reportProgress(1);
        call.finish(ToolResult::text(QStringLiteral("too late")));
    });
    worker.join();
    spin(50); // nothing was posted to the destroyed server
    EXPECT_TRUE(held.isFinished());
}

TEST_F(ToolCallTest, LastHandleDroppedOnAnotherThreadStillAnswers)
{
    LocalClient c(name);
    c.initialize();
    const int id = c.sendRequest(QStringLiteral("tools/call"), callParams());
    ASSERT_TRUE(waitUntil([&] { return pending.isValid(); }));
    std::thread worker(
            [call = std::exchange(pending, ToolCall())]() mutable { call = ToolCall(); });
    worker.join();
    const QJsonObject r = c.waitForResponse(id);
    EXPECT_TRUE(
            r.value(QStringLiteral("result")).toObject().value(QStringLiteral("isError")).toBool())
            << QJsonDocument(r).toJson().toStdString();
}

// --- the catalog snapshot (design: docs/design/0015-threaded-transport.md, phase 2) ---

TEST(Catalog, IsAnImmutableSnapshotReplacedOnEveryChange)
{
    Server s;
    const ServerPrivate *d = ServerPrivate::get(&s);
    const auto before = d->currentCatalog();
    ToolDefinition def;
    def.name = QStringLiteral("added");
    s.addTool(def, [](const QJsonObject &) { return ToolResult(); });
    s.setInstructions(QStringLiteral("read me"));
    s.setServerInfo(QStringLiteral("catalog-test"), QStringLiteral("9.9"));

    const auto after = d->currentCatalog();
    EXPECT_NE(before, after);
    EXPECT_FALSE(before->tools.contains(QStringLiteral("added"))); // the old snapshot is unchanged
    EXPECT_TRUE(after->tools.contains(QStringLiteral("added")));
    const auto full = profileSlot(ToolProfile::Full);
    EXPECT_EQ(after->toolsList.at(full).size(), after->tools.size());
    EXPECT_EQ(after->instructions.at(full), QStringLiteral("read me"));
    EXPECT_EQ(after->name, QStringLiteral("catalog-test"));

    s.removeTool(QStringLiteral("added"));
    EXPECT_FALSE(d->currentCatalog()->tools.contains(QStringLiteral("added")));
}

TEST(Catalog, ToolRemovedAfterDispatchIsReportedWhenStarting)
{
    Server s;
    const ServerPrivate *d = ServerPrivate::get(&s);
    QJsonObject response;
    const auto call = std::make_shared<ToolCallPrivate>();
    call->server = &s;
    call->link = d->homeLink;
    call->toolName = QStringLiteral("vanished");
    call->requestId = 7;
    call->reply = [&response](const QJsonObject &r) { response = r; };
    d->startToolCall(call);
    EXPECT_TRUE(call->finished);
    EXPECT_TRUE(response.value(QStringLiteral("result"))
                        .toObject()
                        .value(QStringLiteral("isError"))
                        .toBool());
    EXPECT_TRUE(resultText(response.value(QStringLiteral("result")).toObject())
                        .contains(QStringLiteral("Unknown tool: vanished")));
}

TEST(Catalog, CallCancelledBeforeItStartsNeverRuns)
{
    Server s;
    const ServerPrivate *d = ServerPrivate::get(&s);
    bool ran = false;
    ToolDefinition def;
    def.name = QStringLiteral("never");
    s.addAsyncTool(def, [&ran](const ToolCall &) { ran = true; });
    const auto call = std::make_shared<ToolCallPrivate>();
    call->server = &s;
    call->link = d->homeLink;
    call->toolName = QStringLiteral("never");
    call->cancel(); // e.g. the client cancelled while the call waited for the server's thread
    d->startToolCall(call);
    EXPECT_FALSE(ran);
    EXPECT_EQ(call->context, nullptr);
}

TEST(EventBuffer, NotificationsWaitingForAFlushAreKeptToTheBuffersSize)
{
    // No flush is set, as when the thread that flushes is blocked: what waits for it stays
    // within the buffer's capacity, newest kept.
    EventBuffer buffer;
    buffer.setCapacity(10);
    for (int i = 0; i < 25; ++i) {
        Event e;
        e.message = QString::number(i);
        buffer.record(e);
    }
    const EventBuffer::Pending pending = buffer.takePending();
    ASSERT_EQ(pending.events.size(), 10);
    EXPECT_EQ(pending.events.constFirst().message, QStringLiteral("15"));
    EXPECT_EQ(pending.events.constLast().message, QStringLiteral("24"));
}

namespace {

/// @brief Sets how long a call waits for app_handover, and puts it back (design 0198).
class LateToolWait
{
public:
    /// @brief Makes a call wait @p wait for app_handover.
    explicit LateToolWait(std::chrono::milliseconds wait)
    {
        ServerPrivate::setLateToolWaitForTests(wait);
    }
    /// @brief Puts the wait back to 5 s.
    ~LateToolWait() { ServerPrivate::setLateToolWaitForTests(std::chrono::seconds(5)); }
    LateToolWait(const LateToolWait &) = delete;
    LateToolWait &operator=(const LateToolWait &) = delete;
};

/// @brief tools/call params for app_handover.
QJsonObject handoverParams()
{
    return QJsonObject{ { QStringLiteral("name"), QStringLiteral("app_handover") },
                        { QStringLiteral("arguments"),
                          QJsonObject{ { QStringLiteral("to"), QStringLiteral("user") } } } };
}

} // namespace

TEST(LateTool, ACallMadeBeforeAppHandoverIsAddedRunsOnceItIs)
{
    // Design 0198: an application without Qt GUI adds app_handover when its thread sets up
    // its turns, which may be after a client's first call.
    Server s;
    const QString name = uniqueName(QStringLiteral("latetool"));
    ASSERT_TRUE(s.listenLocal(name));
    LocalClient c(name);
    c.initialize();
    const int id = c.sendRequest(QStringLiteral("tools/call"), handoverParams());
    // Answered in order: once the ping is, the call has been handled, and is waiting.
    c.waitForResponse(c.sendRequest(QStringLiteral("ping")));
    EXPECT_FALSE(c.hasResponse(id));

    ToolDefinition def;
    def.name = QStringLiteral("app_handover");
    s.addTool(def, [](const QJsonObject &args) {
        return ToolResult::text(QStringLiteral("handed to ")
                                + args.value(QStringLiteral("to")).toString());
    });
    const QJsonObject r = c.waitForResponse(id);
    EXPECT_FALSE(r.contains(QStringLiteral("error"))) << QJsonDocument(r).toJson().constData();
    EXPECT_EQ(resultText(r.value(QStringLiteral("result")).toObject()),
              QStringLiteral("handed to user"));
}

TEST(LateTool, ACallForAppHandoverThatNeverComesIsRefusedWithWhy)
{
    const LateToolWait wait(std::chrono::milliseconds(100));
    Server s;
    const QString name = uniqueName(QStringLiteral("latetool"));
    ASSERT_TRUE(s.listenLocal(name));
    LocalClient c(name);
    c.initialize();
    const QJsonObject r =
            c.waitForResponse(c.sendRequest(QStringLiteral("tools/call"), handoverParams()));
    const QJsonObject error = r.value(QStringLiteral("error")).toObject();
    EXPECT_EQ(error.value(QStringLiteral("code")).toInt(), -32602);
    const QString message = error.value(QStringLiteral("message")).toString();
    EXPECT_TRUE(message.startsWith(QStringLiteral("Unknown tool: app_handover. ")))
            << message.toStdString();
    EXPECT_TRUE(message.contains(QStringLiteral("ThreadPort::setHandover()")))
            << message.toStdString();
    EXPECT_TRUE(message.contains(QStringLiteral("within 0.1 s"))) << message.toStdString();

    // Any other unknown tool is refused at once, as before.
    const QJsonObject other = c.waitForResponse(
            c.sendRequest(QStringLiteral("tools/call"),
                          QJsonObject{ { QStringLiteral("name"), QStringLiteral("nope") } }));
    EXPECT_EQ(other.value(QStringLiteral("error"))
                      .toObject()
                      .value(QStringLiteral("message"))
                      .toString(),
              QStringLiteral("Unknown tool: nope"));
}
