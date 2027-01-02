/// @file server.cpp
/// @brief Server, and ServerPrivate's threads, sessions and notifications. Dispatch is in
///        dispatch.cpp, tool calls in toolcall.cpp.

#include "freeze_p.h"
#include "instance_p.h"
#include "server_p.h"
#include "eventstack_p.h"
#include "stackcapture_p.h"
#include "stalleventsource_p.h"
#include "threadcheck_p.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QRandomGenerator>
#include <QtCore/QThreadPool>
#include <QtCore/QUuid>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <future>

namespace Sonde {

/// @brief Interval of the heartbeat on the server's thread (WorkerThread mode).
constexpr qint64 kHeartbeatMs = 100;
/// @brief How often the worker looks for calls the server's thread is blocked in (0058).
constexpr int kBlockedCheckMs = 200;
/// @brief app_status calls the main thread responding while its heartbeat is at most this late
///        (the default threshold of the stalls source too).
constexpr qint64 kRespondingMs = 250;
/// @brief How many recent stall events app_status shows.
constexpr int kRecentStalls = 3;

// ---------------------------------------------------------------------------
// ServerPrivate
// ---------------------------------------------------------------------------

namespace {

/// @brief Guards workerServers().
std::mutex &workerServersMutex()
{
    static std::mutex mutex;
    return mutex;
}

/// @brief A server whose worker thread is running, and the server's own thread.
struct WorkerServer
{
    ServerPrivate *d; ///< The server.
    QThread *thread; ///< Its thread: only that thread may touch it.
};

/// @brief The servers whose worker thread is running.
QList<WorkerServer> &workerServers()
{
    static QList<WorkerServer> servers;
    return servers;
}

/// @brief A post routine: runs at the start of ~QCoreApplication, while events are still
///        delivered. Once the application object is gone none are, on any thread, so a
///        server destroyed after it (a child of the application) could never stop its worker.
void closeWorkerServers()
{
    QList<WorkerServer> servers;
    {
        const std::scoped_lock lock(workerServersMutex());
        servers = workerServers();
    }
    // Not under the lock: stopping a worker takes it. A server of this thread can't be
    // destroyed meanwhile; one of another thread isn't touched, not even to read.
    for (const WorkerServer &server : std::as_const(servers)) {
        if (server.thread == QThread::currentThread())
            server.d->closeBeforeTheApplicationGoes();
    }
}

/// @brief @p stalls, oldest first, as app_status lists them: with the stacks of the newest that
///        has any, if @p withStacks, and for the others how to get them (design 0152).
QJsonArray briefStalls(const QList<Event> &stalls, bool withStacks)
{
    const auto hasStacks = [](const Event &e) {
        return e.data.contains(QStringLiteral("samples"));
    };
    const auto newest = std::find_if(stalls.crbegin(), stalls.crend(), hasStacks);
    QJsonArray listed;
    for (const Event &e : stalls) {
        Event brief = e;
        if (withStacks && newest != stalls.crend() && e.sequence == newest->sequence) {
            // Once, in the data, where `sonde symbolize` reads them (design 0149).
            brief.message = StallEventSourcePrivate::withoutStacks(e, QStringLiteral(", in data"));
        } else if (hasStacks(e)) {
            brief.message = StallEventSourcePrivate::withoutStacks(
                    e,
                    QStringLiteral(": event_read {\"sources\": [\"stalls\"], "
                                   "\"sinceSequence\": %1, \"limit\": 1}.")
                            .arg(e.sequence - 1));
            for (const auto *key : { "samples", "modules", "threads" })
                brief.data.remove(QLatin1StringView(key));
        }
        if (brief.data.contains(QStringLiteral("threads"))) {
            brief.data.insert(QStringLiteral("threads"),
                              Detail::withoutIdleFrames(
                                      brief.data.value(QStringLiteral("threads")).toArray()));
        }
        listed.append(brief.toJson());
    }
    return listed;
}

} // namespace

ServerPrivate::ServerPrivate(Server *server)
    : q(server), homeLink(std::make_shared<HomeLink>(server)), ioLink(homeLink)
{
    if (qEnvironmentVariableIntValue("SONDE_THREADED") != 0)
        threading = ServerThreading::WorkerThread;
    name = QCoreApplication::applicationName();
    if (name.isEmpty())
        name = QStringLiteral("qt-application");
    version = QCoreApplication::applicationVersion();
    if (version.isEmpty())
        version = QStringLiteral("0.0.0");
    eventsInstance = QString::number(QRandomGenerator::system()->generate64(), 16)
                             .rightJustified(16, QLatin1Char('0'));
    publishCatalog();
    // A call the application's exit drops says so, rather than "internal error".
    if (const auto *app = QCoreApplication::instance()) {
        QObject::connect(app, &QCoreApplication::aboutToQuit, server,
                         [flag = quitting] { *flag = true; });
    }
    // Until the worker starts, the sessions' thread is this one.
    eventBuffer->setFlush(ioLink, [this] { flushEvents(); });
}

ServerPrivate::~ServerPrivate() = default;

void ServerPrivate::ensureIoThread()
{
    if (threading != ServerThreading::WorkerThread || ioThread)
        return;
    ioThread = std::make_unique<QThread>();
    ioThread->setObjectName(QStringLiteral("sonde-io"));
    ioContext = new QObject;
    ioContext->moveToThread(ioThread.get());
    ioLink = std::make_shared<HomeLink>(ioContext, ioThread.get());
    eventBuffer->setFlush(ioLink, [this] { flushEvents(); });
    // The heartbeat: how the worker knows how long this thread hasn't run its event loop.
    lastGuiTickMs = nowMs();
    auto *heartbeat = new QTimer(q);
    heartbeat->setTimerType(Qt::PreciseTimer);
    QObject::connect(heartbeat, &QTimer::timeout, q, [this] { lastGuiTickMs = nowMs(); });
    heartbeat->start(kHeartbeatMs);
    // app_status reads the global thread pool from the worker; the first call
    // creates the pool as a child of the application, so make it here, on the
    // application's thread.
    QThreadPool::globalInstance();
    ioThread->start();
    ioLink->run([this] { scheduleBlockedCheck(); });
    const std::scoped_lock lock(workerServersMutex());
    workerServers().append({ this, q->thread() });
    // Once per application: the list of post routines is emptied as they run.
    qRemovePostRoutine(closeWorkerServers);
    qAddPostRoutine(closeWorkerServers);
}

void ServerPrivate::closeBeforeTheApplicationGoes()
{
    const QSignalBlocker blocker(q); // as in ~Server: the application is being destroyed
    q->close();
    stopIoThread();
}

ToolResult ServerPrivate::appStatus() const
{
    const bool worker = ioThread != nullptr;
    const qint64 now = nowMs();
    const qint64 unresponsive = guiUnresponsiveMs();
    // Calls posted to the server's thread that it hasn't started yet.
    int waiting = 0;
    qint64 oldest = 0;
    for (const SessionPtr &s : sessions) {
        for (const auto &weak : s->activeCalls) {
            const auto c = weak.lock();
            if (!c || c->started || c->finished || c->postedAtMs == 0)
                continue;
            ++waiting;
            oldest = qMax(oldest, now - c->postedAtMs);
        }
    }
    const bool responding = unresponsive <= kRespondingMs;
    // Blocked on purpose by app_freeze (design 0063).
    const bool frozen = Detail::mainThreadFrozen();
    QString text;
    if (!worker) {
        text = QStringLiteral("ServerThread mode: this answer comes from the main thread, so it "
                              "is responding. (With SONDE_THREADED=1, or a Server created with "
                              "ServerThreading::WorkerThread, app_status can also answer while "
                              "the main thread is blocked.)");
    } else if (responding && frozen) {
        // Not late yet, so not "unresponsive"; but not responding either (design 0063).
        text = QStringLiteral("WorkerThread mode: app_freeze has just begun to block the main "
                              "thread, on purpose.");
    } else if (responding) {
        text = QStringLiteral("WorkerThread mode: the main thread is responding.");
    } else {
        text = QStringLiteral(
                       "WorkerThread mode: the main thread has not responded for %1 s. It is "
                       "probably blocked; calls that need it wait, and fail after %2 s.")
                       .arg(static_cast<double>(unresponsive) / 1000.0, 0, 'f', 1)
                       .arg(static_cast<double>(limits.guiResponseTimeout.count()) / 1000.0, 0, 'f',
                            1);
    }
    if (waiting > 0) {
        text += QStringLiteral(" %1 call(s) are waiting for it, the oldest for %2 s.")
                        .arg(waiting)
                        .arg(static_cast<double>(oldest) / 1000.0, 0, 'f', 1);
    }
    if (frozen && !(worker && responding))
        text += QStringLiteral(" app_freeze is blocking it on purpose.");
    // Background work on the global thread pool (QtConcurrent::run, say): design 0042.
    // QThreadPool's counts are read under its lock, so any thread may read them.
    const QThreadPool *pool = QThreadPool::globalInstance();
    const int poolActive = pool ? pool->activeThreadCount() : 0;
    const int poolMax = pool ? pool->maxThreadCount() : 0;
    if (poolActive > 0) {
        text += QStringLiteral(" Background work: %1 of the global thread pool's %2 thread(s) "
                               "are busy.")
                        .arg(poolActive)
                        .arg(poolMax);
    }
    // The last blocks that ended, if a stalls source is installed (the buffer is thread-safe).
    EventFilter stallFilter;
    stallFilter.sources << QStringLiteral("stalls");
    const QList<Event> stalls = queryEvents(stallFilter, kRecentStalls, true);
    QJsonObject fields{ { QStringLiteral("threading"),
                          worker ? QStringLiteral("WorkerThread")
                                 : QStringLiteral("ServerThread") },
                        { QStringLiteral("mainThreadResponding"), responding },
                        { QStringLiteral("mainThreadUnresponsiveMs"), unresponsive },
                        { QStringLiteral("callsWaitingToStart"), waiting },
                        { QStringLiteral("oldestWaitingMs"), oldest },
                        { QStringLiteral("sessions"), visibleSessionCount() },
                        { QStringLiteral("guiResponseTimeoutMs"),
                          static_cast<qint64>(limits.guiResponseTimeout.count()) },
                        { QStringLiteral("threadPool"),
                          QJsonObject{ { QStringLiteral("active"), poolActive },
                                       { QStringLiteral("max"), poolMax } } } };
    if (frozen)
        fields.insert(QStringLiteral("cause"), Detail::freezeCause());
    describeStackSampling(text, fields, false);
    fields.insert(QStringLiteral("recentStalls"),
                  briefStalls(stalls, !fields.contains(QStringLiteral("currentStall"))));
    return ToolResult::structured(fields).setMessage(text);
}

// --- Stack samples during stalls (design 0016) ------------------------------------------

namespace {

/// @brief Whether SONDE_STACK_SAMPLES turns stack samples off.
bool samplesOffByEnvironment()
{
    const QString value = qEnvironmentVariable("SONDE_STACK_SAMPLES").trimmed().toLower();
    return value == QLatin1String("off") || value == QLatin1String("0")
            || value == QLatin1String("false") || value == QLatin1String("no");
}

/// @brief Whether SONDE_STACK_SAMPLES keeps samples to the main thread (design 0061).
bool mainThreadOnlyByEnvironment()
{
    return qEnvironmentVariable("SONDE_STACK_SAMPLES").trimmed().toLower() == QLatin1String("main");
}

} // namespace

void ServerPrivate::updateEventStacks()
{
    // They need no sampler, so whether the server listens doesn't matter.
    const bool on = stackSampling != StackSampling::Off && !samplesOffByEnvironment();
    for (const auto &source : std::as_const(sources)) {
        if (source)
            Detail::setStacksWanted(source, on);
    }
}

void ServerPrivate::updateStackSampling()
{
    stallSources.removeAll(nullptr);
    QString why;
    if (stackSampling == StackSampling::Off) {
        why = QStringLiteral("turned off by the application (Server::setStackSampling)");
    } else if (samplesOffByEnvironment()) {
        why = QStringLiteral("turned off by SONDE_STACK_SAMPLES");
    } else if (!isListening()) {
        why = QStringLiteral("the server isn't listening");
    } else if (stallSources.isEmpty()) {
        why = QStringLiteral(
                "no stalls event source is installed (installStandardTools() adds one)");
    }

    std::vector<std::shared_ptr<Detail::StackSampler>> running;
    QString failure;
    for (const QPointer<StallEventSource> &source : std::as_const(stallSources)) {
        StallEventSourcePrivate *sp = StallEventSourcePrivate::get(source.data());
        if (!why.isEmpty()) {
            sp->stopSampling();
            continue;
        }
        if (source->thread() != q->thread()) {
            sp->stopSampling();
            failure = QStringLiteral("the stalls source lives on another thread than the server");
            continue;
        }
        const bool allThreads =
                stackSampling == StackSampling::DuringStalls && !mainThreadOnlyByEnvironment();
        if (const QString err = sp->startSampling(allThreads); !err.isEmpty()) {
            if (failure.isEmpty()) {
                failure = err;
                qWarning("Sonde: stack samples during stalls are off: %s", qPrintable(err));
            }
            continue;
        }
        running.push_back(sp->sampler);
    }
    const std::scoped_lock lock(samplersMutex);
    samplers = std::move(running);
    if (!why.isEmpty()) {
        samplingNote = std::move(why);
    } else {
        samplingNote = samplers.empty() ? failure : QString();
    }
}

std::pair<std::vector<std::shared_ptr<Detail::StackSampler>>, QString>
ServerPrivate::stackSamplers() const
{
    const std::scoped_lock lock(samplersMutex);
    return { samplers, samplingNote };
}

void ServerPrivate::describeStackSampling(QString &text, QJsonObject &fields,
                                          bool stacksInText) const
{
    auto [running, note] = stackSamplers();
    if (const QString stopped = Detail::StackCapture::stopped(); !stopped.isEmpty()) {
        running.clear(); // they run, but take nothing any more (design 0090)
        note = stopped;
    }
    if (running.empty()) {
        text += QStringLiteral("\nStack samples during stalls: off (%1).").arg(note);
        fields.insert(
                QStringLiteral("stackSamples"),
                QJsonObject{ { QStringLiteral("on"), false }, { QStringLiteral("why"), note } });
        return;
    }
    QJsonObject samples{ { QStringLiteral("on"), true } };
    if (const QString signalNote = Detail::StackCapture::signalNote(); !signalNote.isEmpty()) {
        text += QStringLiteral("\nStack samples during stalls: on; %1.").arg(signalNote);
        samples.insert(QStringLiteral("note"), signalNote);
    }
    fields.insert(QStringLiteral("stackSamples"), samples);
    for (const auto &sampler : running) {
        const Detail::StackSampler::Stall stall = sampler->currentStall();
        if (stall.isEmpty())
            continue;
        QJsonObject current{ { QStringLiteral("samples"), stall.samples },
                             { QStringLiteral("modules"), stall.modules } };
        if (stacksInText) {
            text += QStringLiteral("\nWhere the main thread is now, %1 stack sample(s):\n")
                            .arg(stall.sampleCount())
                    + Detail::formatSamples(stall.samples, stall.modules);
        } else {
            // One line; the stacks are in the data, and in the event (design 0200).
            const QJsonArray latest = stall.samples.isEmpty()
                    ? QJsonArray()
                    : stall.samples.last().toObject().value(QStringLiteral("frames")).toArray();
            const QString where = Detail::whereIn(latest, stall.modules);
            text += QStringLiteral("\nWhere the main thread is now%1: %2 stack sample(s)%3 in "
                                   "currentStall; event_wait {\"sources\": [\"stalls\"]} "
                                   "gives them as text.")
                            .arg(where.isEmpty() ? QString() : QStringLiteral(", ") + where)
                            .arg(stall.sampleCount())
                            .arg(stall.threads.isEmpty()
                                         ? QString()
                                         : QStringLiteral(" and the other threads"));
        }
        if (!stall.threads.isEmpty()) {
            // Taken once, when the stall was reported while it lasted (design 0061).
            if (stacksInText) {
                text += QStringLiteral("\nOther threads, at %1 s:\n")
                                .arg(static_cast<double>(stall.reportedAtMs) / 1000.0, 0, 'f', 1)
                        + Detail::formatThreads(stall.threads, stall.modules);
            }
            current.insert(QStringLiteral("threads"), Detail::withoutIdleFrames(stall.threads));
        }
        fields.insert(QStringLiteral("currentStall"), current);
        break;
    }
}

qint64 ServerPrivate::nowMs()
{
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

qint64 ServerPrivate::guiUnresponsiveMs() const
{
    if (!ioThread)
        return 0;
    return qMax<qint64>(0, nowMs() - lastGuiTickMs - kHeartbeatMs);
}

QString ServerPrivate::notRespondingMessage(const QString &what) const
{
    const qint64 ms = qMax<qint64>(guiUnresponsiveMs(), limits.guiResponseTimeout.count());
    return QStringLiteral(
                   "The application's main thread has not responded for %1 s, so %2 could not "
                   "run. It is probably blocked (a long computation, a synchronous call or a "
                   "deadlock). app_status reports how long; the stalls events say when it "
                   "recovers.")
            .arg(static_cast<double>(ms) / 1000.0, 0, 'f', 1)
            .arg(what);
}

void ServerPrivate::armStartTimeout(const std::shared_ptr<ToolCallPrivate> &call) const
{
    if (!ioThread || limits.guiResponseTimeout <= std::chrono::milliseconds::zero())
        return;
    QTimer::singleShot(limits.guiResponseTimeout, ioObject(),
                       [this, weak = std::weak_ptr<ToolCallPrivate>(call)] {
                           if (const auto c = weak.lock()) {
                               c->expire(ToolResult::error(notRespondingMessage(
                                       QLatin1Char('`') + c->toolName + QLatin1Char('`'))));
                           }
                       });
}

// --- A call that blocks the main thread (design 0058) ------------------------------------

void ServerPrivate::scheduleBlockedCheck()
{
    QTimer::singleShot(kBlockedCheckMs, ioObject(), [this] {
        answerBlockedCalls();
        scheduleBlockedCheck();
    });
}

std::pair<QString, QJsonObject>
ServerPrivate::blockedCallAnswer(const QString &what, qint64 startedMsAgo, bool inside) const
{
    const qint64 blocked = guiUnresponsiveMs();
    const auto seconds = [](qint64 ms) {
        return QString::number(static_cast<double>(ms) / 1000.0, 'f', 1);
    };
    QString text = inside
            ? QStringLiteral("%1 started %2 s ago, and the main thread has been blocked inside "
                             "it for %3 s: it may never finish.")
                      .arg(what, seconds(startedMsAgo), seconds(blocked))
            : QStringLiteral("%1 started %2 s ago and hasn't finished, and the main thread has "
                             "been blocked for %3 s.")
                      .arg(what, seconds(startedMsAgo), seconds(blocked));
    text += QStringLiteral(" If it does finish, what it does still happens, and the stalls "
                           "event that ends the block says how it ended.");
    const qint64 startLimit = limits.guiResponseTimeout.count();
    text += startLimit > 0
            ? QStringLiteral(" Until then, calls that need the main thread fail after %1 s; "
                             "app_status, event_read and event_wait still answer.")
                      .arg(seconds(startLimit))
            : QStringLiteral(" Until then, calls that need the main thread wait for it; "
                             "app_status, event_read and event_wait still answer.");
    QJsonObject fields{ { QStringLiteral("blockedMs"), blocked },
                        { QStringLiteral("startedMsAgo"), startedMsAgo },
                        { QStringLiteral("blockedInside"), inside } };
    describeStackSampling(text, fields, true);
    return { text, fields };
}

void ServerPrivate::answerBlockedCalls()
{
    readsInFlight.removeIf([](const ReadInFlight &r) { return *r.state >= 2; });
    const qint64 limit = limits.blockedCallTimeout.count();
    if (limit <= 0 || guiUnresponsiveMs() < limit)
        return;
    const qint64 now = nowMs();
    // Collected first: answering a call removes it from its session's list.
    std::vector<std::shared_ptr<ToolCallPrivate>> blocked;
    for (const SessionPtr &s : std::as_const(sessions)) {
        for (const auto &weak : std::as_const(s->activeCalls)) {
            const auto c = weak.lock();
            // A call whose handler runs on this thread has no startedAtMs: it isn't blocked.
            if (c && c->started && !c->finished && c->startedAtMs > 0)
                blocked.push_back(c);
        }
    }
    for (const auto &c : blocked) {
        const auto [text, fields] =
                blockedCallAnswer(QLatin1Char('`') + c->toolName + QLatin1Char('`'),
                                  now - c->startedAtMs, !c->handlerReturned);
        c->answerEarly(ToolResult::structured(fields).setMessage(text).setError());
    }
    for (const ReadInFlight &r : std::as_const(readsInFlight)) {
        r.times->answeredAtMs = now; // before the state: the reader reads it after
        int reading = 1;
        if (r.state->compare_exchange_strong(reading, 3)) {
            const auto [text, fields] = blockedCallAnswer(QStringLiteral("reading ") + r.uri,
                                                          now - r.times->startedAtMs, true);
            r.reply(JsonRpc::error(r.id, JsonRpc::InternalError, text));
        }
    }
}

void ServerPrivate::addThreadSafeTool(const ToolDefinition &definition, AsyncToolHandler handler)
{
    insertTool({ definition, std::move(handler), true });
    publishCatalog();
    scheduleListChanged(QStringLiteral("notifications/tools/list_changed"));
}

void ServerPrivate::addThreadSafeResource(const ResourceDefinition &definition,
                                          ResourceReader reader)
{
    Q_ASSERT(!definition.uri.isEmpty());
    resources.insert(definition.uri, { definition, std::move(reader), true });
    publishCatalog();
    scheduleListChanged(QStringLiteral("notifications/resources/list_changed"));
}

void ServerPrivate::runOnIo(const std::function<void()> &fn) const
{
    if (!ioThread || QThread::currentThread() == ioThread.get()) {
        fn();
        return;
    }
    // Waiting is safe because the worker never waits for this thread (design 0015, rule 3).
    // Posted while holding the hand-over mutex, which the posted function takes before it
    // touches anything: so the copy of the closure Qt makes while posting is ordered before
    // the worker reads it, which ThreadSanitizer can't see through Qt's own queue (a blocking
    // queued call copies it after any lock we could hold; found by the chaos test, design
    // 0029). The promise orders fn's writes before we read them.
    std::promise<void> done;
    const std::future<void> finished = done.get_future();
    {
        const std::scoped_lock lock(HomeLink::handOverMutex());
        QMetaObject::invokeMethod(
                ioContext,
                [&fn, &done] {
                    {
                        const std::scoped_lock waitForSender(HomeLink::handOverMutex());
                    }
                    fn();
                    done.set_value();
                },
                Qt::QueuedConnection);
    }
    finished.wait();
}

void ServerPrivate::stopIoThread()
{
    if (!ioThread)
        return;
    {
        const std::scoped_lock lock(workerServersMutex());
        workerServers().removeIf([this](const WorkerServer &s) { return s.d == this; });
    }
    ioThread->quit();
    ioThread->wait();
    // Before the context goes: a post through the link from here on (one of the
    // calls ~Server runs next, say, or an event source recording) is dropped.
    ioLink->clear();
    eventBuffer->setFlush(nullptr, { });
    delete ioContext; // its thread has finished, so it can be deleted from here
    ioContext = nullptr;
    ioThread.reset();
}

SessionPtr ServerPrivate::createSession(const QString &transport, const QObject *listener,
                                        ToolProfile profile)
{
    if (visibleSessionCount() >= limits.maxSessions)
        return nullptr;
    auto s = std::make_shared<Session>();
    s->id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    s->transport = transport;
    s->listener = listener;
    s->profile = profile;
    s->lastActivity.start();
    sessions.insert(s->id, s);
    sessionCounter = visibleSessionCount();
    return s;
}

SessionPtr ServerPrivate::createSessionless(const QString &transport, const QObject *listener,
                                            ToolProfile profile)
{
    // Bounded by the transport's connections instead: one request each (decision 3).
    auto s = std::make_shared<Session>();
    s->id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    s->transport = transport;
    s->listener = listener;
    s->profile = profile;
    s->sessionless = true;
    s->protocolVersion = modernProtocolVersion();
    s->admission = Session::Admission::Admitted; // without admit(): no sessionStarted
    s->listChangesSeen = listChanges;
    s->started = QDateTime::currentDateTime();
    s->lastActivity.start();
    sessions.insert(s->id, s);
    return s;
}

qsizetype ServerPrivate::listensOpen(const Session &session) const
{
    if (!session.sessionless)
        return session.listens.size();
    qsizetype n = 0;
    for (const SessionPtr &s : sessions) {
        if (s->sessionless)
            n += s->listens.size();
    }
    return n;
}

int ServerPrivate::visibleSessionCount() const
{
    return static_cast<int>(std::count_if(sessions.cbegin(), sessions.cend(),
                                          [](const SessionPtr &s) { return !s->sessionless; }));
}

qsizetype ServerPrivate::requestsInFlight(const Session &session) const
{
    if (!session.sessionless)
        return session.activeCalls.size() + session.otherRequestsInFlight;
    // Together, as if they were one session (decision 3).
    qsizetype n = 0;
    for (const SessionPtr &s : sessions) {
        if (s->sessionless)
            n += s->activeCalls.size() + s->otherRequestsInFlight;
    }
    return n;
}

qsizetype ServerPrivate::eventStreamsOpen(const Session &session) const
{
    if (!session.sessionless)
        return session.streams.size();
    qsizetype n = 0;
    for (const SessionPtr &s : sessions) {
        if (s->sessionless)
            n += s->streams.size();
    }
    return n;
}

void ServerPrivate::endSession(const QString &id)
{
    const SessionPtr s = sessions.take(id);
    if (!s)
        return;
    sessionCounter = visibleSessionCount();
    endListens(*s);
    endEventStreams(*s);
    s->notify = nullptr;
    const auto calls = s->activeCalls;
    for (const auto &weak : calls) {
        if (const auto c = weak.lock())
            c->cancel();
    }
    for (const auto &transport : http) {
        if (transport)
            transport->sessionEnded(id);
    }
    if (s->pendingApproval) // the client went away while the application was asked
        s->pendingApproval->settle(false, QStringLiteral("The client went away"), false);
    if (s->admission == Session::Admission::Admitted && !s->sessionless) {
        // Signals are emitted on the server's thread, whichever thread the session lived on.
        homeLink->run([server = QPointer<Server>(q), id] {
            if (server)
                Q_EMIT server->sessionEnded(id);
        });
    }
}

void ServerPrivate::answerOpenCallsOnQuit()
{
    for (const SessionPtr &s : std::as_const(sessions)) {
        const auto calls = s->activeCalls;
        for (const auto &weak : calls) {
            if (const auto c = weak.lock())
                c->finish(ToolCallPrivate::quitResult(c->toolName));
        }
    }
}

void ServerPrivate::notify(Session &session, const QString &method, const QJsonObject &params)
{
    if (session.notify)
        session.notify(JsonRpc::notification(method, params));
}

void ServerPrivate::notifyRequest(Session &session, const QString &requestKey,
                                  const QString &method, const QJsonObject &params)
{
    if (!session.progressOnRequest) {
        notify(session, method, params);
        return;
    }
    // Not on the GET stream, which carries only what belongs to no request (Streamable HTTP);
    // once the request is answered, nothing more may be said of it (Progress, MUST).
    if (const auto it = session.requestStreams.constFind(requestKey);
        it != session.requestStreams.cend() && *it) {
        const NotifyFunction write = *it; // writing may end the session, and the table
        write(JsonRpc::notification(method, params));
    }
}

bool ServerPrivate::aboveWriteMark(qint64 pending) const
{
    return limits.maxPendingWriteBytes > 0 && pending > limits.maxPendingWriteBytes;
}

bool ServerPrivate::belowResumeMark(qint64 pending) const
{
    return limits.maxPendingWriteBytes <= 0 || pending <= limits.maxPendingWriteBytes / 2;
}

QJsonObject ServerPrivate::droppedNotice(const QString &id, qint64 dropped) const
{
    const SessionPtr s = sessions.value(id);
    if (!s || s->admission != Session::Admission::Admitted || s->isModern()
        || LogLevel::Warning < s->logLevel)
        return { };
    return JsonRpc::notification(
            QStringLiteral("notifications/message"),
            QJsonObject{
                    { QStringLiteral("level"), logLevelName(LogLevel::Warning) },
                    { QStringLiteral("logger"), QStringLiteral("sonde") },
                    { QStringLiteral("data"),
                      QStringLiteral("%1 notifications were dropped: this client wasn't reading "
                                     "what was sent to it (ServerLimits::maxPendingWriteBytes)")
                              .arg(dropped) },
            });
}

void ServerPrivate::scheduleListChanged(const QString &method)
{
    // Coalesced on the sessions' thread, which sends them. Counted now, after the catalog that has the change was published: a session or
    // listen that reads the count as this or later has fetched, or will fetch, that catalog.
    const quint64 change = ++listChanges;
    ioLink->run([this, method, change] {
        const bool first = pendingListChanged.isEmpty();
        const auto known = pendingListChanged.constFind(method);
        pendingListChanged.insert(
                method, known == pendingListChanged.cend() ? change : qMax(*known, change));
        if (!first)
            return;
        QTimer::singleShot(0, ioObject(), [this] {
            // Through ioLink again: a change made before the worker started (addTool()
            // before listen*()) scheduled this on the server's thread, and the worker
            // may own the sessions by now. Broadcasting from here would write to its
            // sockets from the wrong thread.
            ioLink->run([this] {
                const auto methods = std::exchange(pendingListChanged, { });
                for (auto it = methods.cbegin(); it != methods.cend(); ++it)
                    notifyListChanged(it.key(), it.value());
            });
        });
    });
}

// ---------------------------------------------------------------------------
// Server
// ---------------------------------------------------------------------------

#if defined(__ELF__)
namespace {
// An ELF note, owner "Sonde", type 1, saying that this program has Sonde in it, in every
// program that creates a server: libsonde-inject finds it in the main program's loaded
// headers, stripped or not, and steps aside (design 0117's implementation notes). A Linux
// executable doesn't export the constructor's symbol, which is how it is found on macOS.
// GCC and clang give a section named .note.* the note type, and linkers keep notes even
// with --gc-sections.
struct SondeNote
{
    std::uint32_t ownerSize = 6; // "Sonde" and its terminator
    std::uint32_t descriptionSize = 0;
    std::uint32_t type = 1;
    std::array<char, 8> owner{ 'S', 'o', 'n', 'd', 'e', '\0', '\0', '\0' }; // padded to 4
};
[[gnu::used, gnu::section(".note.sonde"), gnu::aligned(4)]] const SondeNote kSondeNote;
} // namespace
#endif

Server::Server(QObject *parent) : QObject(parent), d(std::make_unique<ServerPrivate>(this)) { }

Server::Server(ServerThreading threading, QObject *parent) : Server(parent)
{
    d->threading = threading;
}

Server::~Server()
{
    // No signals from a half-destroyed object: block them before tearing down
    // the transports, whose destructors end their sessions. A receiver may be
    // our parent, already partly destroyed (QObject deletes children last).
    const QSignalBlocker blocker(this);
    // Close the transports and end the sessions on their thread (cancelling
    // their calls), then stop the worker, if there is one.
    close();
    d->stopIoThread();
    // Cancel callbacks posted by the worker while it ended the sessions run now,
    // before the registries go (design 0015, "Starting and stopping").
    QCoreApplication::sendPostedEvents(this);
    // From here on, posts from other threads (a call finished on a worker
    // thread, say) are dropped instead of reaching this half-destroyed object.
    // Code on this thread still runs inline.
    d->homeLink->clear();
    d->ioLink->clear();
    d->eventBuffer->setFlush(nullptr, { }); // sources on other threads may still record
}

void Server::setStackSampling(StackSampling sampling)
{
    SONDE_CHECK_THREAD(this);
    d->stackSampling = sampling;
    d->updateEventStacks();
    d->updateStackSampling();
}

StackSampling Server::stackSampling() const
{
    SONDE_CHECK_THREAD(this);
    return d->stackSampling;
}

ServerThreading Server::threading() const
{
    SONDE_CHECK_THREAD(this);
    return d->threading;
}

void Server::setServerInfo(const QString &name, const QString &version)
{
    SONDE_CHECK_THREAD(this);
    d->name = name;
    d->version = version;
    d->publishCatalog();
}

QString Server::serverName() const
{
    SONDE_CHECK_THREAD(this);
    return d->name;
}
QString Server::serverVersion() const
{
    SONDE_CHECK_THREAD(this);
    return d->version;
}

void Server::setInstructions(const QString &instructions)
{
    SONDE_CHECK_THREAD(this);
    d->paragraphs.clear();
    if (!instructions.isEmpty())
        d->paragraphs.append({ instructions, ToolProfile::Monitor, ToolProfile::Full });
    d->publishCatalog();
}

void Server::appendInstructions(const QString &paragraph)
{
    SONDE_CHECK_THREAD(this);
    d->appendInstructions(paragraph, ToolProfile::Monitor);
}

QString Server::instructions() const
{
    SONDE_CHECK_THREAD(this);
    return d->instructionsFor(ToolProfile::Full);
}

void ServerPrivate::appendInstructions(const QString &text, ToolProfile lowest, ToolProfile highest)
{
    if (text.isEmpty())
        return;
    // Every profile that would get it already does: a tool set installed twice, say.
    const bool everywhere =
            std::all_of(kAllProfiles.cbegin(), kAllProfiles.cend(), [&](ToolProfile p) {
                return p < lowest || p > highest || instructionsFor(p).contains(text);
            });
    if (everywhere)
        return;
    paragraphs.append({ text, lowest, highest });
    publishCatalog();
}

QString ServerPrivate::instructionsFor(ToolProfile profile) const
{
    QStringList kept;
    for (const Paragraph &p : paragraphs) {
        if (p.lowest <= profile && profile <= p.highest)
            kept.append(p.text);
    }
    // Below full, the agent learns first that it can't act (design 0081, section 5).
    if (profile != ToolProfile::Full && !kept.isEmpty()) {
        kept.prepend(QStringLiteral("This endpoint is for monitoring: it reads the application "
                                    "and never changes it."));
    }
    return kept.join(QStringLiteral("\n\n"));
}

void ServerPrivate::putInstructions(QJsonObject &result, ToolProfile profile) const
{
    const QString &text = currentCatalog()->instructions.at(profileSlot(profile));
    if (text.isEmpty()) {
        result.remove(QStringLiteral("instructions"));
    } else {
        result.insert(QStringLiteral("instructions"), text);
    }
}

ToolProfile ServerPrivate::profileOf(const ToolDefinition &definition)
{
    if (definition.profile)
        return *definition.profile;
    // Without one, only a tool that says it changes nothing leaves full (decision 4).
    return definition.annotations.value(QStringLiteral("readOnlyHint")).toBool()
            ? ToolProfile::Observe
            : ToolProfile::Full;
}

QString ServerPrivate::notInProfile(const QString &tool, ToolProfile profile)
{
    return QStringLiteral("%1 isn't available: this endpoint is for %2.")
            .arg(tool,
                 profile == ToolProfile::Monitor ? QStringLiteral("monitoring")
                                                 : QStringLiteral("observing"));
}

bool Server::listenHttp(const QHostAddress &address, quint16 port, const QString &path)
{
    return listenHttp(address, port, ToolProfile::Full, path);
}

bool Server::listenHttp(const QHostAddress &address, quint16 port, ToolProfile profile,
                        const QString &path)
{
    SONDE_CHECK_THREAD(this);
    d->ensureIoThread();
    bool ok = false;
    // The transport lives, and is created, on the sessions' thread.
    d->runOnIo([&] {
        auto &current = d->http.at(profileSlot(profile));
        // Keep the current listener until the new one is up, so a failed attempt
        // changes nothing. Restarting on the same port has to release it first.
        if (current && port != 0 && port == current->port())
            current.reset();
        auto transport = std::make_unique<HttpTransport>(d.get(), profile);
        transport->setAuthToken(d->httpTokenFor(profile));
        if (!transport->listen(address, port, path))
            return;
        current = std::move(transport);
        ok = true;
    });
    d->updateStackSampling();
    return ok;
}

bool Server::isListeningHttp() const
{
    return isListeningHttp(ToolProfile::Full);
}
bool Server::isListeningHttp(ToolProfile profile) const
{
    SONDE_CHECK_THREAD(this);
    bool listening = false;
    d->runOnIo([&] { listening = d->http.at(profileSlot(profile)) != nullptr; });
    return listening;
}
quint16 Server::httpPort() const
{
    return httpPort(ToolProfile::Full);
}
quint16 Server::httpPort(ToolProfile profile) const
{
    SONDE_CHECK_THREAD(this);
    quint16 port = 0;
    d->runOnIo([&] {
        const auto &http = d->http.at(profileSlot(profile));
        port = http ? http->port() : 0;
    });
    return port;
}

QUrl Server::httpUrl() const
{
    return httpUrl(ToolProfile::Full);
}
QUrl Server::httpUrl(ToolProfile profile) const
{
    SONDE_CHECK_THREAD(this);
    QUrl url;
    d->runOnIo([&] { url = d->httpUrlOnIo(profile); });
    return url;
}

QUrl ServerPrivate::httpUrlOnIo(ToolProfile profile) const
{
    const auto &transport = http.at(profileSlot(profile));
    if (!transport)
        return { };
    QHostAddress addr = transport->address();
    if (addr == QHostAddress::Any || addr == QHostAddress::AnyIPv4
        || addr == QHostAddress::LocalHost) {
        addr = QHostAddress(QHostAddress::LocalHost);
    } else if (addr == QHostAddress::AnyIPv6) {
        addr = QHostAddress(QHostAddress::LocalHostIPv6);
    }
    QUrl url;
    url.setScheme(QStringLiteral("http"));
    url.setHost(addr.toString());
    url.setPort(transport->port());
    url.setPath(transport->path());
    return url;
}

bool ServerPrivate::isListening() const
{
    bool listening = false;
    runOnIo([&] {
        listening =
                std::any_of(http.cbegin(), http.cend(), [](const auto &t) { return t != nullptr; })
                || std::any_of(local.cbegin(), local.cend(),
                               [](const auto &t) { return t != nullptr; });
    });
    return listening;
}

QString ServerPrivate::httpTokenFor(ToolProfile profile) const
{
    const QString &own = httpTokens.at(profileSlot(profile));
    return own.isEmpty() ? httpTokens.at(profileSlot(ToolProfile::Full)) : own;
}

void Server::setHttpAuthToken(const QString &token)
{
    setHttpAuthToken(token, ToolProfile::Full);
}

void Server::setHttpAuthToken(const QString &token, ToolProfile profile)
{
    SONDE_CHECK_THREAD(this);
    d->runOnIo([&] {
        d->httpTokens.at(profileSlot(profile)) = token;
        // The full token is also that of a listener without its own.
        for (const auto &transport : d->http) {
            if (transport)
                transport->setAuthToken(d->httpTokenFor(transport->profile()));
        }
    });
}

bool Server::listenLocal(const QString &name)
{
    return listenLocal(name, ToolProfile::Full);
}

bool Server::listenLocal(const QString &name, ToolProfile profile)
{
    SONDE_CHECK_THREAD(this);
    d->ensureIoThread();
    bool ok = false;
    d->runOnIo([&] {
        auto &current = d->local.at(profileSlot(profile));
        // As in listenHttp(): keep the current listener unless the new one is up,
        // except when restarting on the same name, which must be released first.
        if (current && current->serverName() == name)
            current.reset();
        auto transport = std::make_unique<LocalTransport>(d.get(), profile);
        if (!transport->listen(name))
            return;
        current = std::move(transport);
        ok = true;
    });
    d->updateStackSampling();
    return ok;
}

bool Server::isListeningLocal() const
{
    return isListeningLocal(ToolProfile::Full);
}
bool Server::isListeningLocal(ToolProfile profile) const
{
    SONDE_CHECK_THREAD(this);
    bool listening = false;
    d->runOnIo([&] { listening = d->local.at(profileSlot(profile)) != nullptr; });
    return listening;
}
QString Server::localServerName() const
{
    return localServerName(ToolProfile::Full);
}
QString Server::localServerName(ToolProfile profile) const
{
    SONDE_CHECK_THREAD(this);
    QString name;
    d->runOnIo([&] {
        const auto &local = d->local.at(profileSlot(profile));
        name = local ? local->fullServerName() : QString();
    });
    return name;
}

namespace {

/// @brief Where a SONDE_HTTP value asks to listen: `<port>`, `<host>:<port>`, with
///        `{instance}` in place of the port (designs 0018 and 0019).
struct HttpSetting
{
    QHostAddress host{ QHostAddress::LocalHost }; ///< Address to bind.
    quint16 port = 0; ///< Port to bind.
};

/// @brief The host part of a SONDE_HTTP value (127.0.0.1, with a warning, if it is invalid).
QHostAddress httpHost(QString hostPart)
{
    if (hostPart.startsWith(QLatin1Char('[')) && hostPart.endsWith(QLatin1Char(']')))
        hostPart = hostPart.mid(1, hostPart.size() - 2);
    if (hostPart == QLatin1StringView("localhost"))
        return { QHostAddress::LocalHost };
    if (QHostAddress parsed; parsed.setAddress(hostPart))
        return parsed;
    qWarning("Sonde: invalid host in SONDE_HTTP: %s (using 127.0.0.1)", qPrintable(hostPart));
    return { QHostAddress::LocalHost };
}

/// @brief Parses SONDE_HTTP's @p value, warning about what is wrong with it.
///
/// With `{instance}`, the port is the first free one of its range from the
/// key's choice on, so two checkouts whose keys pick the same port don't clash
/// (design 0019).
std::optional<HttpSetting> httpSetting(const QString &value)
{
    QString error;
    const auto range = Instance::portRange(value, &error);
    if (!error.isEmpty()) {
        qWarning("Sonde: %s in SONDE_HTTP: %s", qPrintable(error), qPrintable(value));
        return std::nullopt;
    }
    HttpSetting setting;
    const QString expanded = range ? Instance::expandHttp(value, &error).value_or(value) : value;
    QString portPart = expanded;
    if (const qsizetype colon = expanded.lastIndexOf(QLatin1Char(':')); colon >= 0) {
        setting.host = httpHost(expanded.left(colon));
        portPart = expanded.mid(colon + 1);
    }
    bool ok = false;
    const uint port = portPart.toUInt(&ok);
    if (!ok || port > 65535) {
        qWarning("Sonde: invalid port in SONDE_HTTP: %s", qPrintable(value));
        return std::nullopt;
    }
    setting.port = static_cast<quint16>(port);
    if (range) {
        setting.port = Instance::freePort(setting.host, *range);
        if (setting.port == 0) {
            qWarning("Sonde: cannot listen: no free port in %u-%u for SONDE_HTTP: %s", range->low,
                     range->high, qPrintable(value));
            return std::nullopt;
        }
    }
    return setting;
}

} // namespace

bool Server::listenFromEnvironment()
{
    SONDE_CHECK_THREAD(this);
    ToolProfile profile = ToolProfile::Full;
    if (const QString name = qEnvironmentVariable("SONDE_PROFILE").trimmed(); !name.isEmpty()) {
        const auto parsed = toolProfileFromName(name);
        if (!parsed) {
            // Not full instead: a typo must not give a client more than was asked for.
            qWarning("Sonde: cannot listen: SONDE_PROFILE is %s, not full, observe or monitor",
                     qPrintable(name));
            return false;
        }
        profile = *parsed;
    }
    bool any = false;
    const QString http = qEnvironmentVariable("SONDE_HTTP").trimmed();
    if (const auto setting = http.isEmpty() ? std::nullopt : httpSetting(http)) {
        // The token first: the transport answers as soon as it listens.
        if (const QString token = qEnvironmentVariable("SONDE_TOKEN"); !token.isEmpty())
            setHttpAuthToken(token, profile);
        if (listenHttp(setting->host, setting->port, profile))
            any = true;
    }

    // {instance} gives each checkout an endpoint of its own (design 0018).
    const QString local = Instance::expandLocal(qEnvironmentVariable("SONDE_LOCAL").trimmed());
    if (!local.isEmpty() && listenLocal(local, profile))
        any = true;

    return any;
}

void Server::close()
{
    SONDE_CHECK_THREAD(this);
    d->runOnIo([this] {
        // Before the transports go, which write what is queued as they close.
        if (*d->quitting)
            d->answerOpenCallsOnQuit();
        for (auto &transport : d->http)
            transport.reset();
        for (auto &transport : d->local)
            transport.reset();
        const auto ids = d->sessions.keys();
        for (const QString &id : ids)
            d->endSession(id);
    });
    d->updateStackSampling();
}

void Server::addTool(const ToolDefinition &definition, ToolHandler handler)
{
    SONDE_CHECK_THREAD(this);
    addAsyncTool(definition, [d = d.get(), handler = std::move(handler)](const ToolCall &call) {
        const ToolResult result = handler(call.arguments());
        // Before the reply: a client that asks app_status the moment it has the answer finds
        // the server's thread as it is, back from the handler, not late by the handler's time.
        d->lastGuiTickMs = ServerPrivate::nowMs();
        call.finish(result);
    });
}

void Server::addAsyncTool(const ToolDefinition &definition, AsyncToolHandler handler)
{
    SONDE_CHECK_THREAD(this);
    Q_ASSERT(!definition.name.isEmpty());
    d->insertTool({ definition, std::move(handler) });
    d->publishCatalog();
    d->scheduleListChanged(QStringLiteral("notifications/tools/list_changed"));
}

bool Server::removeTool(const QString &name)
{
    SONDE_CHECK_THREAD(this);
    if (!d->tools.remove(name))
        return false;
    d->publishCatalog();
    d->scheduleListChanged(QStringLiteral("notifications/tools/list_changed"));
    return true;
}

bool Server::hasTool(const QString &name) const
{
    SONDE_CHECK_THREAD(this);
    return d->tools.contains(name);
}
QStringList Server::toolNames() const
{
    SONDE_CHECK_THREAD(this);
    return d->tools.keys();
}

void Server::addResource(const ResourceDefinition &definition, ResourceReader reader)
{
    SONDE_CHECK_THREAD(this);
    Q_ASSERT(!definition.uri.isEmpty());
    d->resources.insert(definition.uri, { definition, std::move(reader) });
    d->publishCatalog();
    d->scheduleListChanged(QStringLiteral("notifications/resources/list_changed"));
}

bool Server::removeResource(const QString &uri)
{
    SONDE_CHECK_THREAD(this);
    if (!d->resources.remove(uri))
        return false;
    d->publishCatalog();
    d->scheduleListChanged(QStringLiteral("notifications/resources/list_changed"));
    return true;
}

bool Server::addResourceTemplate(const ResourceTemplateDefinition &definition,
                                 ResourceTemplateReader reader)
{
    SONDE_CHECK_THREAD(this);
    QString problem;
    std::optional<Detail::UriTemplate> pattern =
            Detail::UriTemplate::parse(definition.uriTemplate, &problem);
    if (!pattern) {
        qWarning("Sonde: resource template %s not added: %s",
                 qUtf8Printable(definition.uriTemplate), qUtf8Printable(problem));
        return false;
    }
    ServerPrivate::ResourceTemplateEntry entry{ definition, std::move(reader),
                                                std::move(*pattern) };
    const auto same = std::find_if(d->resourceTemplates.begin(), d->resourceTemplates.end(),
                                   [&definition](const auto &t) {
                                       return t.definition.uriTemplate == definition.uriTemplate;
                                   });
    if (same != d->resourceTemplates.end()) {
        *same = std::move(entry); // keeps its place (D3)
    } else {
        d->resourceTemplates.push_back(std::move(entry));
    }
    d->publishCatalog();
    d->scheduleListChanged(QStringLiteral("notifications/resources/list_changed"));
    return true;
}

bool Server::removeResourceTemplate(const QString &uriTemplate)
{
    SONDE_CHECK_THREAD(this);
    const auto it = std::find_if(
            d->resourceTemplates.begin(), d->resourceTemplates.end(),
            [&uriTemplate](const auto &t) { return t.definition.uriTemplate == uriTemplate; });
    if (it == d->resourceTemplates.end())
        return false;
    d->resourceTemplates.erase(it);
    d->publishCatalog();
    d->scheduleListChanged(QStringLiteral("notifications/resources/list_changed"));
    return true;
}

void Server::notifyResourceUpdated(const QString &uri)
{
    SONDE_CHECK_THREAD(this);
    d->notifyResourceUpdated(uri);
}

void Server::sendLogMessage(LogLevel level, const QString &logger, const QJsonValue &data)
{
    SONDE_CHECK_THREAD(this);
    d->sendLogMessage(level, logger, data);
}

void ServerPrivate::sendLogMessage(LogLevel level, const QString &logger, const QJsonValue &data)
{
    QJsonObject params{ { QStringLiteral("level"), logLevelName(level) },
                        { QStringLiteral("data"), data } };
    if (!logger.isEmpty())
        params.insert(QStringLiteral("logger"), logger);
    // Every event comes through here; sessions belong to their own thread.
    ioLink->run([d = this, level, params] {
        const auto all = d->sessions;
        for (const SessionPtr &s : all) {
            // 2026-07-28 clients get none: the Events extension is theirs (0073, decision 4).
            if (s->admission == Session::Admission::Admitted && !s->isModern()
                && level >= s->logLevel)
                d->notify(*s, QStringLiteral("notifications/message"), params);
        }
    });
}

int Server::sessionCount() const
{
    SONDE_CHECK_THREAD(this);
    return d->sessionCounter;
}

void Server::setLimits(const ServerLimits &limits)
{
    SONDE_CHECK_THREAD(this);
    d->runOnIo([&] {
        d->limits = limits;
        for (const auto &transport : d->http) {
            if (transport)
                transport->applyLimits();
        }
    });
}
ServerLimits Server::limits() const
{
    SONDE_CHECK_THREAD(this);
    ServerLimits l;
    d->runOnIo([&] { l = d->limits; });
    return l;
}

} // namespace Sonde
