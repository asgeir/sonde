/// @file logeventsource.cpp
/// @brief LogEventSource: Qt message handler that turns log output into events.

#include <sonde/logeventsource.h>

#include "log_p.h"
#include "eventsource_p.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QHash>
#include <QtCore/QLoggingCategory>
#include <QtCore/QMutex>
#include <QtCore/QPointer>
#include <QtCore/QThread>

#include <array>
#include <atomic>

namespace Sonde {

namespace {

/// Process-wide state of the message handler. Qt allows exactly one handler,
/// so this is necessarily global; it is reached through a function to keep
/// initialization order well defined.
struct HandlerState
{
    QMutex mutex; ///< Guards instance, and changes to installed.
    LogEventSource *instance = nullptr; ///< The active source, if any.
    std::atomic<QtMessageHandler> previous{ nullptr }; ///< Handler to chain to.
    /// @brief Whether messageHandler() is part of Qt's handler chain. It can stay
    ///        there, passing messages through, after its source is gone (see ~LogEventSource).
    ///        Atomic so the category filter can read it without the mutex: the filter
    ///        can run while this thread holds it (a category created in a slot post() calls).
    std::atomic<bool> installed{ false };
    /// @brief Whether a source is active (instance is set); atomic for the same reason.
    std::atomic<bool> listening{ false };
};

/// @brief The process-wide handler state.
HandlerState &state()
{
    // Never destroyed: Qt keeps calling our handler and filter, from any thread,
    // after static destructors have run.
    static auto *s = new HandlerState;
    return *s;
}

/// @brief Set while this thread is inside messageHandler() (recursion guard).
bool &inHandler()
{
    thread_local bool flag = false;
    return flag;
}

// --- Categories captured for Sonde only ---------------------------------

/// @brief Severity rank of a message type: debug 0, info 1, warning 2, critical 3, fatal 4.
int rank(QtMsgType type)
{
    switch (type) {
    case QtDebugMsg:
        return 0;
    case QtInfoMsg:
        return 1;
    case QtWarningMsg:
        return 2;
    case QtCriticalMsg:
        return 3;
    case QtFatalMsg:
        return 4;
    }
    return 4;
}

/// @brief Process-wide state of LogEventSource::captureCategory().
struct CaptureState
{
    QMutex mutex; ///< Guards everything but the atomics.
    /// @brief The captured categories, with the lowest level turned on for each.
    QHash<QByteArray, QtMsgType> captured;
    /// @brief For each captured category: whether the application's rules enable
    ///        debug, info, warning and critical (by rank()).
    QHash<QByteArray, std::array<bool, 4>> applicationEnabled;
    /// @brief The filter that was installed before ours; asked first.
    std::atomic<QLoggingCategory::CategoryFilter> previous{ nullptr };
    bool filterInstalled = false; ///< Whether categoryFilter() is part of Qt's filter chain.
    std::atomic<bool> any{ false }; ///< Whether anything is captured (the handler's fast path).
};

/// @brief The process-wide capture state.
CaptureState &capture()
{
    // Never destroyed: Qt keeps calling our handler and filter, from any thread,
    // after static destructors have run.
    static auto *s = new CaptureState;
    return *s;
}

/// @brief Our category filter: the previous filter decides, then captured categories are turned on.
void categoryFilter(QLoggingCategory *category)
{
    if (const QLoggingCategory::CategoryFilter previous = capture().previous.load())
        previous(category);
    const QByteArray name(category->categoryName());
    const QMutexLocker lock(&capture().mutex);
    const auto it = capture().captured.constFind(name);
    if (it == capture().captured.cend())
        return;
    capture().applicationEnabled.insert(name,
                                        { category->isDebugEnabled(), category->isInfoEnabled(),
                                          category->isWarningEnabled(),
                                          category->isCriticalEnabled() });
    // Only while a source is listening: nothing would record the messages otherwise.
    if (!state().listening.load())
        return;
    const int lowest = rank(it.value());
    const std::array<QtMsgType, 4> types{ QtDebugMsg, QtInfoMsg, QtWarningMsg, QtCriticalMsg };
    for (const QtMsgType type : types) {
        if (rank(type) >= lowest)
            category->setEnabled(type, true);
    }
}

/// @brief Runs the filter chain again over every category, so a change in what is captured applies.
///
/// Qt has no call for that, but installing a filter applies it to every existing
/// category. If a filter was installed after ours, it is put back on top (it
/// chains to ours, and installing it applies the whole chain).
void applyCaptureFilter()
{
    {
        const QMutexLocker lock(&capture().mutex);
        if (capture().captured.isEmpty())
            return;
    }
    // Not under our mutex: installFilter() calls categoryFilter() for every category.
    static auto *installMutex = new QMutex; // never destroyed, like the states
    const QMutexLocker lock(installMutex);
    const QLoggingCategory::CategoryFilter old = QLoggingCategory::installFilter(categoryFilter);
    bool first = false;
    {
        const QMutexLocker captureLock(&capture().mutex);
        first = !capture().filterInstalled;
        capture().filterInstalled = true;
    }
    if (first) {
        capture().previous = old;
        QLoggingCategory::installFilter(categoryFilter); // again, now that previous is set
    } else if (old != categoryFilter) {
        QLoggingCategory::installFilter(old);
    }
}

/// @brief Whether a message of @p type in @p category should reach the previous handler.
///
/// Messages of a captured category reach it only at levels the application's own rules enable.
bool forwardToApplication(QtMsgType type, const char *category)
{
    if (type == QtFatalMsg || !capture().any.load() || !category)
        return true;
    const QMutexLocker lock(&capture().mutex);
    const auto it = capture().applicationEnabled.constFind(QByteArray(category));
    if (it == capture().applicationEnabled.cend())
        return true;
    return it.value().at(static_cast<std::size_t>(rank(type)));
}

/// @brief Maps a Qt message type to an MCP log level.
LogLevel levelFor(QtMsgType type)
{
    switch (type) {
    case QtDebugMsg:
        return LogLevel::Debug;
    case QtInfoMsg:
        return LogLevel::Info;
    case QtWarningMsg:
        return LogLevel::Warning;
    case QtCriticalMsg:
        return LogLevel::Error;
    case QtFatalMsg:
        return LogLevel::Critical;
    }
    return LogLevel::Info;
}

/// @brief The event for one log message (without the "thread" field).
Event eventFor(QtMsgType type, const QMessageLogContext &context, const QString &message)
{
    Event e;
    e.timestamp = QDateTime::currentDateTime();
    e.source = QStringLiteral("log");
    e.level = levelFor(type);
    e.message = message;
    if (context.category && qstrcmp(context.category, "default") != 0)
        e.category = QString::fromUtf8(context.category);
    if (context.file)
        e.data.insert(QStringLiteral("file"), QString::fromUtf8(context.file));
    if (context.line)
        e.data.insert(QStringLiteral("line"), context.line);
    if (context.function)
        e.data.insert(QStringLiteral("function"), QString::fromUtf8(context.function));
    return e;
}

/// @brief The calling thread's objectName, or its id if it has none.
QString currentThreadName()
{
    const QString name = QThread::currentThread()->objectName();
    return name.isEmpty() ? QStringLiteral("0x%1").arg(
                                    reinterpret_cast<quintptr>(QThread::currentThreadId()), 0, 16)
                          : name;
}

/// @brief Hands @p e to the active source, if there is one.
///
/// The handler can run deep inside arbitrary code (including our own
/// transports), so it never re-enters the server: on the source's thread the
/// event is queued; from other threads it is emitted, and the server's
/// receiver only records it and queues the rest (see EventBuffer).
void post(Event e)
{
    const QMutexLocker lock(&state().mutex);
    LogEventSource *source = state().instance;
    if (!source)
        return;
    if (QThread::currentThread() != source->thread()) {
        // Another thread: emitted here (under the lock, which keeps the source
        // alive), so the server buffers it even while the source's thread is
        // blocked. The server's receiver only does bookkeeping and queues the rest.
        e.data.insert(QStringLiteral("thread"), currentThreadName());
        Q_EMIT source->eventOccurred(e);
        return;
    }
    const QPointer<LogEventSource> target(source);
    QMetaObject::invokeMethod(
            source,
            [target, e] {
                if (target)
                    Q_EMIT target->eventOccurred(e);
            },
            Qt::QueuedConnection);
}

/// @brief The installed Qt message handler: queues an event, then chains to the previous handler.
void messageHandler(QtMsgType type, const QMessageLogContext &context, const QString &message)
{
    if (!inHandler()) {
        inHandler() = true; // anything logged while we capture goes straight through
        post(eventFor(type, context, message));
        inHandler() = false;
    }
    if (!forwardToApplication(type, context.category))
        return;
    if (QtMessageHandler previous = state().previous.load())
        previous(type, context, message);
}

/// @brief The schema of the events' data: what eventFor() and post() put in it.
QJsonObject dataSchema()
{
    using Schema::property;
    return Detail::closedObject({
            { QStringLiteral("file"),
              property(JsonType::String,
                       QStringLiteral("Source file of the log call, when the build records it.")) },
            { QStringLiteral("line"),
              property(JsonType::Integer, QStringLiteral("Line of the log call in file.")) },
            { QStringLiteral("function"),
              property(JsonType::String, QStringLiteral("Function that logged.")) },
            { QStringLiteral("thread"),
              property(JsonType::String,
                       QStringLiteral("Thread that logged, by objectName or id; only for "
                                      "another thread than the source's (usually the main "
                                      "thread).")) },
            { QStringLiteral("dropped"),
              property(JsonType::Integer,
                       QStringLiteral("Lines from Sonde::log() dropped just before this one, "
                                      "the queue being full.")) },
    });
}

/// @brief Makes @p source the active instance unless one exists. @return Whether it did.
bool claimInstance(LogEventSource *source)
{
    const QMutexLocker lock(&state().mutex);
    if (state().instance)
        return false;
    state().instance = source;
    state().listening = true;
    return true;
}

/// @brief The event for @p line, from Sonde::log() (design 0102).
Event eventFor(const Detail::LogLine &line)
{
    Event e;
    e.timestamp = QDateTime::fromMSecsSinceEpoch(line.msSinceEpoch);
    e.source = QStringLiteral("log");
    e.level = line.level;
    e.message = QString::fromStdString(line.message);
    if (!line.category.empty())
        e.category = QString::fromStdString(line.category);
    if (!line.thread.empty())
        e.data.insert(QStringLiteral("thread"), QString::fromStdString(line.thread));
    if (line.droppedBefore > 0)
        e.data.insert(QStringLiteral("dropped"), static_cast<qint64>(line.droppedBefore));
    return e;
}

/// @brief Emits the lines Sonde::log() kept, from @p source.
void emitLogLines(LogEventSource *source)
{
    for (const Detail::LogLine &line : Detail::takeLogLines())
        Q_EMIT source->eventOccurred(eventFor(line));
}

/// @brief Sonde::log()'s wake: hands the waiting lines to the active source as post() hands
///        a Qt message, emitted here from another thread, queued on the source's own.
void deliverLogLines()
{
    const QMutexLocker lock(&state().mutex); // keeps the source alive
    LogEventSource *source = state().instance;
    if (!source)
        return;
    if (QThread::currentThread() != source->thread()) {
        emitLogLines(source);
        return;
    }
    const QPointer<LogEventSource> target(source);
    QMetaObject::invokeMethod(
            source,
            [target] {
                if (target)
                    emitLogLines(target);
            },
            Qt::QueuedConnection);
}

} // namespace

/// @brief LogEventSource's private part.
class LogEventSourcePrivate
{
public:
    bool active = false; ///< Whether this instance owns the message handler.
};

LogEventSource::LogEventSource(QObject *parent)
    : EventSource(QStringLiteral("log"),
                  QStringLiteral("Qt log output (qDebug/qInfo/qWarning/qCritical, including "
                                 "categorized logging)"),
                  parent),
      d(new LogEventSourcePrivate{ claimInstance(this) })
{
    Detail::setEventDataSchema(this, dataSchema());
    if (!d->active) {
        qWarning("Sonde: only one LogEventSource can be active at a time");
        return;
    }
    {
        const QMutexLocker lock(&state().mutex);
        if (!state().installed) {
            // Returns the default handler if no custom one was installed.
            state().previous = qInstallMessageHandler(messageHandler);
            state().installed = true;
        }
        // Otherwise our handler is still in the chain from an earlier source (see
        // the destructor); installing it again would make the chain loop.
    }
    applyCaptureFilter(); // captured categories turn on now that something listens

    // Lines from Sonde::log() (design 0102): those kept until now, at the next turn of the
    // loop (once the server has connected this source), then each batch as post() hands
    // on a Qt message, so a line from another thread arrives while this one is blocked.
    Detail::setLogWake(deliverLogLines);
    const QPointer<LogEventSource> self(this);
    QMetaObject::invokeMethod(
            this,
            [self] {
                if (self)
                    emitLogLines(self);
            },
            Qt::QueuedConnection);
}

bool LogEventSource::isActive() const
{
    return d->active;
}

LogEventSource::~LogEventSource()
{
    if (!d->active)
        return;
    Detail::setLogWake({ }); // once it returns, nothing posts to this source

    {
        const QMutexLocker lock(&state().mutex);
        state().instance = nullptr;
        state().listening = false;
        // Put the previous handler back, but only if ours is still the current one.
        // If something installed its own handler after us, that handler chains to
        // ours: keep both, with ours passing messages through to the previous one.
        const QtMessageHandler current = qInstallMessageHandler(state().previous.load());
        if (current == messageHandler) {
            state().installed = false;
        } else {
            qInstallMessageHandler(current);
        }
    }
    // Nothing records captured categories now: hand them back to the application's rules.
    applyCaptureFilter();
}

void LogEventSource::captureCategory(const QByteArray &category, QtMsgType lowest)
{
    {
        const QMutexLocker lock(&capture().mutex);
        capture().captured.insert(category, lowest);
        capture().any = true;
    }
    applyCaptureFilter();
}

void Detail::deliverQueuedLogLines()
{
    QPointer<LogEventSource> source;
    {
        const QMutexLocker lock(&state().mutex);
        source = state().instance;
    }
    // Only on the source's thread, where it is deleted too: it can't go before this ends.
    // Outside the lock: the emissions run receivers, and one that logs would take it again.
    if (source && QThread::currentThread() == source->thread())
        QCoreApplication::sendPostedEvents(source, QEvent::MetaCall);
}

} // namespace Sonde
