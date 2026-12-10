/// @file signaltrace.cpp
/// @brief signal_trace_start / signal_trace_stop: every signal a subtree emits during an action
///        (design 0021).

#include "server_p.h"
#include "signalcapture_p.h"
#include "signalspy_p.h"

#include <sonde/eventsource.h>
#include <sonde/objecttree.h>
#include <sonde/schema.h>

#include <QtCore/QCoreApplication>
#include <QtCore/QElapsedTimer>
#include <QtCore/QEvent>
#include <QtCore/QHash>
#include <QtCore/QJsonArray>
#include <QtCore/QMap>
#include <QtCore/QMutex>
#include <QtCore/QPointer>
#include <QtCore/QRegularExpression>
#include <QtCore/QSet>
#include <QtCore/QThread>
#include <QtCore/QTimer>
#include <QtCore/QVarLengthArray>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <functional>
#include <memory>
#include <shared_mutex>
#include <utility>
#include <vector>

namespace Sonde {

using namespace ObjectTree;
using Detail::declarativeSignalEmitted;
using Detail::DeclarativeSignalEmitted;
using Detail::SignalSpyCallbacks;
using Detail::signalSpyCallbackSet;

namespace {

constexpr int kMaxTraces = 4; ///< Most traces active at once.
constexpr int kMaxObjects = 2000; ///< Most objects in one trace.
constexpr int kMaxConnections = 20000; ///< Most signal connections in one trace.
constexpr int kMaxRecorded = 500; ///< Most emissions of one trace recorded as events.
/// @brief Most emissions of one signal of one object recorded as events, so a
///        frequent signal leaves room for the rarer ones (design 0042).
constexpr int kMaxRecordedPerSignal = 100;
constexpr int kMaxCappedNamed = 5; ///< Most capped signals the summary's message names.
constexpr int kDefaultDurationMs = 5000; ///< How long a trace lasts by default.
constexpr int kMaxDurationMs = 60000; ///< Longest a trace can last.
constexpr int kMaxSummaryRows = 200; ///< Most (object, signal) rows in a summary.
constexpr int kKeptEnded = 8; ///< Summaries of ended traces kept for signal_trace_stop.
/// @brief Most emissions the summary lists one by one, in the order they began (design 0086).
constexpr int kMaxOrderLines = 40;

/// @brief Name of the event source the emissions go to (shared with signal_watch).
constexpr QLatin1StringView kSourceName("signals");

// --- A meta-object built at runtime ----------------------------------------

/// @brief A meta-object with one slot for each traced signal of a class, built at runtime.
///
/// Each traced signal is connected to its own slot, so the method index that
/// qt_metacall() receives says which signal fired, from any thread. The slots
/// take no arguments: Qt accepts a slot with fewer arguments than its signal,
/// and a direct connection still hands qt_metacall() the signal's own argv.
///
/// The tables are written in the layout moc generates, at revision 12 (Qt
/// 6.8's moc). Later Qt versions must keep reading that revision, since
/// applications built against 6.8 run on them. The technique is the one in
/// Volker Krause's "DIY moc: Dynamic Meta Objects" (Qt Developer Days 2014).
///
/// Built meta-objects are kept for the life of the process: Qt 6.8 assumes
/// a meta-object's strings stay where they are (only later versions know the
/// AllocatedMetaObject flag), and QMetaMethod::name() points into them. They
/// are shared by every handler with the same slot names, so there are few.
class SlotMetaObject
{
public:
    /// @brief The meta-object whose slots are named @p names, in order.
    static const QMetaObject *get(const QList<QByteArray> &names)
    {
        static QMutex mutex;
        static QHash<QByteArray, SlotMetaObject *> cache;
        const QByteArray key = names.join(',');
        const QMutexLocker lock(&mutex);
        auto it = cache.constFind(key);
        if (it == cache.cend()) {
            // Kept for the life of the process.
            it = cache.insert(key,
                              new SlotMetaObject(names)); // NOLINT(cppcoreguidelines-owning-memory)
        }
        return &it.value()->m_meta;
    }

private:
    /// @brief Builds the tables for slots named @p names.
    explicit SlotMetaObject(const QList<QByteArray> &names)
    {
        const auto count = static_cast<uint>(names.size());

        // Strings: the class name, each slot's name, and the empty tag.
        QList<QByteArray> strings{ QByteArrayLiteral("SondeSignalTrace") };
        strings << names << QByteArray();
        const auto stringCount = static_cast<std::size_t>(strings.size());
        std::size_t chars = 0;
        for (const QByteArray &string : strings)
            chars += static_cast<std::size_t>(string.size()) + 1;
        // Offsets and sizes come first, then the characters; offsets count from the start.
        const std::size_t header = 2 * stringCount * sizeof(uint);
        m_strings.assign(2 * stringCount + (chars + sizeof(uint) - 1) / sizeof(uint), 0);
        auto *bytes = reinterpret_cast<char *>(
                m_strings
                        .data()); // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast): moc's string table layout
        std::size_t offset = header;
        for (std::size_t i = 0; i < stringCount; ++i) {
            const QByteArray &string = strings.at(static_cast<qsizetype>(i));
            m_strings.at(2 * i) = static_cast<uint>(offset);
            m_strings.at(2 * i + 1) = static_cast<uint>(string.size());
            std::memcpy(
                    bytes + offset, string.constData(),
                    static_cast<std::size_t>(
                            string.size())); // NOLINT(cppcoreguidelines-pro-bounds-pointer-arithmetic): within m_strings
            offset += static_cast<std::size_t>(string.size()) + 1; // the 0 is already there
        }

        // The data: header, one entry per slot, each slot's return type, end marker.
        constexpr uint kRevision = 12;
        constexpr uint kHeaderSize = 14;
        constexpr uint kIntsPerMethod = 6;
        constexpr uint kPublicSlot = 0x02U | 0x08U; // AccessPublic | MethodSlot
        const uint tag = count + 1; // the empty string
        m_data = { kRevision,
                   0, // class name
                   0,         0, // class info
                   count,     count ? kHeaderSize : 0, // methods
                   0,         0, // properties
                   0,         0, // enums
                   0,         0, // constructors
                   0, // flags
                   0 }; // signals
        const uint parameters = kHeaderSize + count * kIntsPerMethod;
        for (uint i = 0; i < count; ++i) {
            // name, argc, parameters, tag, flags, metatype offset
            m_data.insert(m_data.end(), { 1 + i, 0, parameters + i, tag, kPublicSlot, 1 + i });
        }
        for (uint i = 0; i < count; ++i)
            m_data.push_back(static_cast<uint>(QMetaType::Void)); // return type
        m_data.push_back(0); // end of data

        // Meta types: the class's own (none: Qt looks it up by name, and finds
        // nothing), then each slot's return type.
        m_metaTypes.assign(count + 1, QMetaType::fromType<void>().iface());
        m_metaTypes.front() = nullptr;

        m_meta.d.superdata = QMetaObject::SuperData::link<QObject::staticMetaObject>();
        m_meta.d.stringdata = m_strings.data();
        m_meta.d.data = m_data.data();
        m_meta.d.static_metacall = nullptr;
        m_meta.d.relatedMetaObjects = nullptr;
        m_meta.d.metaTypes = m_metaTypes.data();
        m_meta.d.extradata = nullptr;
    }

    std::vector<uint> m_strings; ///< moc's string table: offsets and sizes, then characters.
    std::vector<uint> m_data; ///< moc's data table.
    std::vector<const QtPrivate::QMetaTypeInterface *> m_metaTypes; ///< moc's metatype table.
    QMetaObject m_meta{ }; ///< The meta-object built from them.
};

// --- Traces -----------------------------------------------------------------

class Trace;

/// @brief Connects every traced signal of one object, and follows its children.
///
/// Has no Q_OBJECT: its meta-object is a SlotMetaObject with one slot per
/// signal, and qt_metacall() handles calls to them.
class TraceHandler : public QObject
{
public:
    /// @brief Connects @p signalList of @p sender, which is @p depth below the trace's root.
    ///        @p spied: Qt's signal-spy callbacks record the emissions, not the connections
    ///        (design 0086).
    TraceHandler(Trace *trace, QObject *sender, int depth, QList<QMetaMethod> signalList,
                 bool spied);
    Q_DISABLE_COPY_MOVE(TraceHandler)
    ~TraceHandler() override = default;

    /// @brief The SlotMetaObject.
    const QMetaObject *metaObject() const override { return m_meta; }
    /// @brief Calls of the slots go to emitted(); everything else to QObject.
    int qt_metacall(QMetaObject::Call call, int id, void **argv) override;
    /// @brief Notices children being added to the sender.
    bool eventFilter(QObject *watched, QEvent *event) override;

    /// @brief The traced object.
    QObject *traced() const { return m_sender.data(); }
    /// @brief How far below the trace's root it is.
    int depth() const { return m_depth; }
    /// @brief How many of its signals are connected.
    int connections() const { return m_connections; }
    /// @brief describeBrief() of the object, taken when the trace started.
    const QString &brief() const { return m_brief; }
    /// @brief idFor() of the object.
    const QString &id() const { return m_id; }
    /// @brief The traced signal behind slot @p slot.
    const QMetaMethod &signalAt(int slot) const { return m_signals.at(slot); }
    /// @brief The slot of each traced signal, by the signal's index among all its class's
    ///        signals, as Qt's signal-spy callbacks give it.
    QHash<int, int> slotsBySignalIndex() const;
    /// @brief Records emission @p number of @p signal, with @p args, inside emission @p in
    ///        (0 for none). Main thread only.
    void record(const QMetaMethod &signal, const QVariantList &args, qint64 number, qint64 in);
    /// @brief Stops hearing the traced object at once, and goes when it does.
    ///
    /// Not deleted now: a worker thread may be emitting one of the object's signals into
    /// this handler at this moment, and Qt's disconnect doesn't wait for that. Once the
    /// object is destroyed, nothing can be.
    ///
    /// Its signals are disconnected through their handles, so an object of another thread is
    /// never touched: it may be being destroyed at this moment. An object of this thread
    /// loses the event filter too, so retired handlers don't pile up filters on it (design
    /// 0092); another thread's keeps it, and it does nothing once the trace is gone. The
    /// handler's destroyed connection, made when the trace connected the object, deletes it
    /// (Trace::connectObject()).
    void retire()
    {
        for (const QMetaObject::Connection &c : std::as_const(m_signalConnections))
            QObject::disconnect(c);
        m_signalConnections.clear();
        if (m_senderThread == QThread::currentThread() && m_sender)
            m_sender->removeEventFilter(this);
        setParent(nullptr); // outlives the trace
    }

private:
    /// @brief One emission of signal @p slot, whose arguments are argv[1..n].
    void emitted(int slot, void **argv);

    QPointer<Trace> m_trace; ///< The trace (also this object's parent).
    QPointer<QObject> m_sender; ///< The traced object.
    /// Its thread when traced, while it has this handler's event filter: retire() reads this
    /// rather than the object. Null once the object moved to another thread, which took the
    /// filter off (eventFilter()).
    QThread *m_senderThread = nullptr;
    int m_depth; ///< Below the root.
    bool m_spied; ///< The callbacks record, not the connections.
    QList<QMetaMethod> m_signals; ///< The traced signals, by slot.
    const QMetaObject *m_meta; ///< One slot per signal.
    QString m_brief; ///< describeBrief() of the sender.
    QString m_id; ///< idFor() of the sender.
    int m_connections = 0; ///< Signals actually connected.
    QList<QMetaObject::Connection> m_signalConnections; ///< Their handles, for retire().
};

// --- Qt's signal-spy callbacks (design 0086) -----------------------------------

/// @brief What a trace shares with the signal-spy callbacks, which run on any thread.
struct TraceCounter
{
    std::atomic<qint64> emissions{ 0 }; ///< Emissions numbered so far.
    std::atomic<bool> ended{ false }; ///< Set as the trace ends: nothing more is numbered.
};

/// @brief One traced object of one trace, as the callbacks look it up.
struct SpyTarget
{
    std::shared_ptr<TraceCounter> trace; ///< The trace's counter.
    TraceHandler *handler = nullptr; ///< Alive while it is in the registry.
    QHash<int, int> slotOf; ///< The handler's slot, by signal index.
};

/// @brief The objects the callbacks look for, and whether Sonde's set is installed.
///
/// Traces start and end on the main thread, which alone writes; the callbacks read, on
/// every thread. A handler leaves the registry before it can be deleted.
class SpyRegistry
{
public:
    /// @brief The registry: never destroyed, since a callback may run as the process ends.
    static SpyRegistry &get()
    {
        static auto *const registry = new SpyRegistry; // NOLINT(cppcoreguidelines-owning-memory)
        return *registry;
    }

    /// @brief A trace starts using the callbacks, installing Sonde's set if no trace uses
    ///        them yet. @return An empty string, or why the trace has to use connections.
    QString acquire();
    /// @brief A trace stops using them; the last one removes Sonde's set, if it is still
    ///        the one installed.
    void release();
    /// @brief Adds @p target, for the emissions of @p sender.
    void add(QObject *sender, SpyTarget target);
    /// @brief Removes @p trace's targets: all, or those of @p sender only.
    void remove(const TraceCounter *trace, QObject *sender = nullptr);

    /// Guards targets. Not a QReadWriteLock: signalBegin() reads it on every emission in the
    /// process, from every thread, and Qt's contended path allocates from a lock-free free
    /// list that ThreadSanitizer reports racing with itself (seen in the threaded chaos run).
    std::shared_mutex lock;
    QHash<QObject *, QList<SpyTarget>> targets; ///< By sender.
    /// @brief Counts installations, so a callback can tell its thread's stack of emissions
    ///        from one left over from an earlier one (a set removed mid-emission).
    std::atomic<quint64> epoch{ 0 };

private:
    SpyRegistry() = default;
    int m_users = 0; ///< Traces using the callbacks. Main thread only.
};

/// @brief What a trace counted for one signal of one object.
struct TraceRow
{
    QString object; ///< describeBrief() of the object.
    QString objectId; ///< idFor() of the object.
    QString signature; ///< The signal's signature.
    qint64 count = 0; ///< Emissions.
    qint64 first = 0; ///< Number (within the trace) of the first emission.
    qint64 last = 0; ///< Number of the last emission.
    qint64 recorded = 0; ///< Emissions recorded as events.

    /// @brief Whether it was emitted more often than its share of events allows.
    bool capped() const { return count > recorded && recorded >= kMaxRecordedPerSignal; }
};

/// @brief What a trace leaves behind: its summary, as text and as JSON.
struct TraceSummary
{
    QString text; ///< For people: the trace_end event's message.
    QJsonObject json; ///< The same, structured.
    QString message; ///< What json doesn't say: the tool result's `$message` (design 0040).
};

/// @brief How a trace is set up: the signal_trace_start arguments.
struct TraceOptions
{
    int id = 0; ///< Trace id.
    QPointer<QObject> root; ///< The subtree's root; null for every root.
    int maxDepth = -1; ///< How far below the root; -1 for no limit.
    QRegularExpression include; ///< Signal names to trace (empty pattern: all).
    QRegularExpression exclude; ///< Signal names to leave out (empty pattern: none).
    int durationMs = kDefaultDurationMs; ///< When it ends by itself.
};

/// @brief One running trace: its handlers, counts and timer.
class Trace : public QObject
{
public:
    /// @brief Called once the trace has ended, with its summary.
    using EndedCallback = std::function<void(Trace *, const TraceSummary &)>;

    /// @brief Sets up a trace reporting to @p events (also its parent); connect() starts it.
    Trace(TraceOptions options, EventSource *events, EndedCallback ended)
        : QObject(events),
          m_options(std::move(options)),
          m_events(events),
          m_ended(std::move(ended))
    {
        m_timer.setSingleShot(true);
        connect(&m_timer, &QTimer::timeout, this,
                [this] { end(QStringLiteral("after %1 ms").arg(m_options.durationMs)); });
    }
    Q_DISABLE_COPY_MOVE(Trace)
    /// @brief Retires the handlers of a trace that didn't end (the source is going): they
    ///        are its children, and another thread may be emitting into one.
    ~Trace() override
    {
        stopSpying();
        for (TraceHandler *handler : std::as_const(m_handlers))
            handler->retire();
    }

    /// @brief Connects the subtree and starts the timer.
    void start()
    {
        m_heardWhy = SpyRegistry::get().acquire();
        m_spied = m_heardWhy.isEmpty();
        if (QObject *root = m_options.root.data()) {
            connectSubtree(root, 0);
            connect(root, &QObject::destroyed, this,
                    [this] { end(QStringLiteral("its root was destroyed")); });
        } else {
            for (QObject *top : roots())
                connectSubtree(top, 0);
        }
        m_clock.start();
        m_timer.start(m_options.durationMs);
    }

    /// @brief Trace id.
    int id() const { return m_options.id; }
    /// @brief Objects connected.
    int objectCount() const { return static_cast<int>(m_handlers.size()); }
    /// @brief Signal connections made.
    int connectionCount() const { return m_connections; }
    /// @brief Objects left out because they live in another thread.
    int otherThreadCount() const { return m_otherThread; }
    /// @brief Objects left out because of the limits.
    int overLimitCount() const { return m_overLimit; }
    /// @brief Whether the trace has ended.
    bool hasEnded() const { return m_hasEnded; }
    /// @brief Whether Qt's signal-spy callbacks record its emissions, in the order they
    ///        began (design 0086).
    bool spied() const { return m_spied; }
    /// @brief Why not, when they don't.
    const QString &heardWhy() const { return m_heardWhy; }

    /// @brief Records one emission of @p signal of @p handler's object: emission @p number
    ///        (0: the next one), inside emission @p in (0 for none). Main thread only.
    void record(TraceHandler *handler, const QMetaMethod &signal, const QVariantList &args,
                qint64 number = 0, qint64 in = 0)
    {
        if (m_hasEnded)
            return;
        const SignalCapture::Guard guard; // what recording emits isn't traced in turn
        if (number == 0)
            number = ++m_counter->emissions;
        const QString signature = QString::fromLatin1(signal.methodSignature());
        const auto key = std::make_pair(handler->id(), signature);
        auto it = m_rowIndex.constFind(key);
        if (it == m_rowIndex.cend()) {
            it = m_rowIndex.insert(key, static_cast<int>(m_rows.size()));
            m_rows.push_back({ handler->brief(), handler->id(), signature, 0, number, number, 0 });
        }
        TraceRow &row = m_rows.at(static_cast<std::size_t>(it.value()));
        ++row.count;
        // A worker's emission is recorded later, on this thread, so numbers may come late.
        row.first = std::min(row.first, number);
        row.last = std::max(row.last, number);

        // QQuickItem announces its visual children this way; follow them like QObject children.
        if (signal.name() == "childrenChanged")
            scheduleRescan(handler->traced());

        if (m_recorded >= kMaxRecorded || row.recorded >= kMaxRecordedPerSignal) {
            ++m_notRecorded;
            return;
        }
        ++m_recorded;
        ++row.recorded;
        QStringList texts;
        const QJsonArray values = SignalCapture::toJson(args, &texts);
        const QString text = QStringLiteral("%1 %2(%3)")
                                     .arg(handler->brief(), QString::fromLatin1(signal.name()),
                                          texts.join(QStringLiteral(", ")));
        QJsonObject data{ { QStringLiteral("trace"), m_options.id },
                          { QStringLiteral("emission"), number },
                          { QStringLiteral("object"), handler->id() },
                          { QStringLiteral("signal"), signature },
                          { QStringLiteral("arguments"), values } };
        if (in > 0)
            data.insert(QStringLiteral("in"), in);
        m_events->emitEvent(LogLevel::Info, text, QStringLiteral("trace"), data);
        if (m_spied && m_order.size() < static_cast<std::size_t>(kMaxOrderLines))
            m_order.push_back({ number, in, text });
    }

    /// @brief Connects the children of @p object that aren't connected yet, once the event loop runs.
    ///
    /// Deferred: a child added in its constructor isn't fully constructed yet.
    void scheduleRescan(QObject *object)
    {
        if (!object || m_hasEnded)
            return;
        const bool first = m_pendingRescans.isEmpty();
        m_pendingRescans << QPointer<QObject>(object);
        if (first)
            QTimer::singleShot(0, this, [this] { rescan(); });
    }

    /// @brief Notes that the object of @p handler was destroyed, and drops the handler.
    void objectDestroyed(TraceHandler *handler, QObject *object)
    {
        if (m_spied)
            SpyRegistry::get().remove(m_counter.get(), object);
        m_destroyed << handler->brief();
        m_handlers.remove(object);
        handler->deleteLater();
    }

    /// @brief Ends the trace (once), giving @p reason in the summary.
    void end(const QString &reason)
    {
        if (m_hasEnded)
            return;
        m_hasEnded = true;
        m_timer.stop();
        stopSpying();
        for (TraceHandler *handler : std::as_const(m_handlers))
            handler->retire();
        m_handlers.clear();
        const TraceSummary summary = makeSummary(reason);
        m_events->emitEvent(LogLevel::Info, summary.text, QStringLiteral("trace_end"),
                            summary.json);
        if (m_ended)
            m_ended(this, summary);
        deleteLater();
    }

private:
    /// @brief Stops the callbacks recording for this trace (once): its handlers leave the
    ///        registry before any can be deleted.
    void stopSpying()
    {
        m_counter->ended.store(true);
        if (!m_spied)
            return;
        m_spied = false;
        m_stoppedSpying = true;
        SpyRegistry::get().remove(m_counter.get());
        SpyRegistry::get().release();
    }

    /// @brief The signals of @p mo to trace: by the include and exclude patterns, without
    ///        moc's clones and destroyed() (reported separately).
    QList<QMetaMethod> signalsToTrace(const QMetaObject *mo) const
    {
        QList<QMetaMethod> list;
        for (int i = 0; i < mo->methodCount(); ++i) {
            const QMetaMethod m = mo->method(i);
            if (m.methodType() != QMetaMethod::Signal || m.name() == "destroyed")
                continue;
            if ((static_cast<unsigned int>(m.attributes())
                 & static_cast<unsigned int>(QMetaMethod::Cloned))
                != 0) {
                continue;
            }
            const QString name = QString::fromLatin1(m.name());
            if (!m_options.include.pattern().isEmpty() && !m_options.include.match(name).hasMatch())
                continue;
            if (!m_options.exclude.pattern().isEmpty() && m_options.exclude.match(name).hasMatch())
                continue;
            list << m;
        }
        return list;
    }

    /// @brief Connects @p object, @p depth below the root, unless it is already. @return Whether it is now.
    bool connectObject(QObject *object, int depth)
    {
        if (m_handlers.contains(object))
            return true;
        if (object->thread() != thread()) {
            ++m_otherThread;
            return false;
        }
        const QList<QMetaMethod> list = signalsToTrace(object->metaObject());
        if (m_handlers.size() >= kMaxObjects
            || m_connections + static_cast<int>(list.size()) > kMaxConnections) {
            ++m_overLimit;
            return false;
        }
        auto *handler = new TraceHandler(this, object, depth, list, m_spied);
        m_connections += handler->connections();
        m_handlers.insert(object, handler);
        if (m_spied) {
            SpyRegistry::get().add(object, { m_counter, handler, handler->slotsBySignalIndex() });
        }
        // After the trace ends, the handler is retired, and goes with the object.
        connect(object, &QObject::destroyed, handler,
                [trace = QPointer<Trace>(this), handler, object] {
                    if (trace && !trace->hasEnded()) {
                        trace->objectDestroyed(handler, object);
                    } else {
                        handler->deleteLater();
                    }
                });
        return true;
    }

    /// @brief Connects @p object and, within the depth limit, everything below it.
    void connectSubtree(QObject *object, int depth)
    {
        if (!connectObject(object, depth))
            return;
        if (m_options.maxDepth >= 0 && depth >= m_options.maxDepth)
            return;
        for (QObject *child : ObjectTree::children(object))
            connectSubtree(child, depth + 1);
    }

    /// @brief Connects the new children of the objects scheduleRescan() was given.
    void rescan()
    {
        const QList<QPointer<QObject>> pending = std::exchange(m_pendingRescans, { });
        for (const QPointer<QObject> &object : pending) {
            if (!object || m_hasEnded)
                continue;
            const TraceHandler *handler = m_handlers.value(object.data());
            if (!handler)
                continue;
            if (m_options.maxDepth >= 0 && handler->depth() >= m_options.maxDepth)
                continue;
            for (QObject *child : ObjectTree::children(object.data()))
                connectSubtree(child, handler->depth() + 1);
        }
    }

    /// @brief The signals that reached their limit of recorded events, as
    ///        "object signal", at most kMaxCappedNamed of them; empty if none did.
    QString cappedNames() const
    {
        QStringList names;
        qsizetype capped = 0;
        for (const TraceRow &row : m_rows) {
            if (!row.capped())
                continue;
            if (++capped <= kMaxCappedNamed)
                names << row.object + QLatin1Char(' ') + row.signature;
        }
        if (capped > kMaxCappedNamed)
            names << QStringLiteral("%1 more").arg(capped - kMaxCappedNamed);
        return names.join(QStringLiteral(", "));
    }

    /// @brief The summary, for the event and for signal_trace_stop.
    TraceSummary makeSummary(const QString &reason) const
    {
        QSet<QString> objects;
        for (const TraceRow &row : m_rows)
            objects.insert(row.objectId);
        QStringList lines;
        QStringList notes; // the lines that aren't one signal's row
        const qint64 emissions = m_counter->emissions.load();
        lines << QStringLiteral("Trace %1 ended (%2), after %3 ms: %4 emission(s) of %5 "
                                "signal(s) from %6 object(s); %7 recorded as events from '%8'.")
                         .arg(m_options.id)
                         .arg(reason)
                         .arg(m_clock.isValid() ? m_clock.elapsed() : 0)
                         .arg(emissions)
                         .arg(m_rows.size())
                         .arg(objects.size())
                         .arg(m_recorded)
                         .arg(kSourceName);
        QJsonArray rows;
        const auto shown = std::min<std::size_t>(m_rows.size(), kMaxSummaryRows);
        for (std::size_t i = 0; i < shown; ++i) {
            const TraceRow &row = m_rows.at(i);
            const QString numbers = row.count == 1
                    ? QStringLiteral("#%1").arg(row.first)
                    : QStringLiteral("#%1..#%2").arg(row.first).arg(row.last);
            lines << QStringLiteral("  %1x %2 %3 (%4%5)")
                             .arg(row.count)
                             .arg(row.object, row.signature, numbers,
                                  row.capped() ? QStringLiteral(", %1 recorded").arg(row.recorded)
                                               : QString());
            rows.append(QJsonObject{ { QStringLiteral("object"), row.objectId },
                                     { QStringLiteral("description"), row.object },
                                     { QStringLiteral("signal"), row.signature },
                                     { QStringLiteral("count"), row.count },
                                     { QStringLiteral("first"), row.first },
                                     { QStringLiteral("last"), row.last },
                                     { QStringLiteral("recorded"), row.recorded },
                                     { QStringLiteral("capped"), row.capped() } });
        }
        notes << lines.constFirst();
        const bool began = m_spied || m_stoppedSpying;
        if (began && !m_order.empty()) {
            // Each under the one it happened inside (design 0086).
            notes << QStringLiteral("In the order they began%1:")
                             .arg(m_recorded > kMaxOrderLines
                                          ? QStringLiteral(" (the first %1)").arg(kMaxOrderLines)
                                          : QString());
            std::vector<OrderLine> order = m_order;
            std::sort(order.begin(), order.end(),
                      [](const OrderLine &a, const OrderLine &b) { return a.number < b.number; });
            QHash<qint64, int> depths;
            for (const OrderLine &line : order) {
                const int depth = line.in > 0 ? depths.value(line.in, 0) + 1 : 0;
                depths.insert(line.number, depth);
                notes << QStringLiteral("%1#%2 %3")
                                 .arg(QString(qsizetype{ 2 } * (depth + 1), QLatin1Char(' ')))
                                 .arg(line.number)
                                 .arg(line.text);
            }
        } else if (!began && emissions > 1) {
            notes << QStringLiteral("In the order the trace heard them (%1): a signal emitted "
                                    "inside a slot is listed before the signal that called it.")
                             .arg(m_heardWhy);
        }
        if (m_rows.size() > shown) {
            notes << QStringLiteral("  ... and %1 more signal(s); read the events for them")
                             .arg(m_rows.size() - shown);
        }
        if (!m_destroyed.isEmpty()) {
            notes << QStringLiteral("Destroyed during the trace: %1")
                             .arg(m_destroyed.join(QStringLiteral(", ")));
        }
        if (m_notRecorded > 0) {
            notes << QStringLiteral("Counted above but not recorded as events (limit %1 per "
                                    "signal, %2 per trace): %3.")
                             .arg(kMaxRecordedPerSignal)
                             .arg(kMaxRecorded)
                             .arg(m_notRecorded);
        }
        if (const QString capped = cappedNames(); !capped.isEmpty()) {
            notes << QStringLiteral("Reached the limit of %1 per signal: %2; 'exclude' leaves "
                                    "such a signal out.")
                             .arg(kMaxRecordedPerSignal)
                             .arg(capped);
        }
        if (emissions == 0)
            notes << QStringLiteral("Nothing was emitted.");
        lines << notes.mid(1);
        return { lines.join(QLatin1Char('\n')),
                 { { QStringLiteral("trace"), m_options.id },
                   { QStringLiteral("reason"), reason },
                   { QStringLiteral("emissions"), emissions },
                   { QStringLiteral("order"),
                     began ? QStringLiteral("began") : QStringLiteral("heard") },
                   { QStringLiteral("recorded"), m_recorded },
                   { QStringLiteral("notRecorded"), m_notRecorded },
                   { QStringLiteral("signals"), rows },
                   { QStringLiteral("destroyed"), QJsonArray::fromStringList(m_destroyed) } },
                 notes.join(QLatin1Char('\n')) };
    }

    TraceOptions m_options; ///< What to trace.
    QPointer<EventSource> m_events; ///< The "signals" source.
    EndedCallback m_ended; ///< Told when the trace ends.
    QHash<QObject *, TraceHandler *> m_handlers; ///< Handlers by traced object.
    int m_connections = 0; ///< Signal connections made.
    int m_otherThread = 0; ///< Objects left out: another thread.
    int m_overLimit = 0; ///< Objects left out: the limits.
    std::vector<TraceRow> m_rows; ///< Counts by (object, signal), in order of first emission.
    QHash<std::pair<QString, QString>, int>
            m_rowIndex; ///< Index into m_rows by (object id, signature).
    /// @brief Numbers the emissions, shared with the callbacks.
    std::shared_ptr<TraceCounter> m_counter = std::make_shared<TraceCounter>();
    bool m_spied = false; ///< The callbacks record its emissions, until it ends.
    bool m_stoppedSpying = false; ///< They did, and it ended.
    QString m_heardWhy; ///< Why the callbacks don't, when they don't.
    /// @brief One emission, for the list in the order they began.
    struct OrderLine
    {
        qint64 number = 0; ///< Its number.
        qint64 in = 0; ///< The emission it happened inside, or 0.
        QString text; ///< As its event says it.
    };
    std::vector<OrderLine> m_order; ///< The first kMaxOrderLines recorded emissions.
    qint64 m_recorded = 0; ///< Emissions recorded as events.
    qint64 m_notRecorded = 0; ///< Emissions past the limit, only counted.
    QStringList m_destroyed; ///< Objects destroyed during the trace.
    QList<QPointer<QObject>> m_pendingRescans; ///< Objects whose children to look at.
    QTimer m_timer; ///< Ends the trace after durationMs.
    QElapsedTimer m_clock; ///< Since the trace started.
    bool m_hasEnded = false; ///< Whether end() ran.
};

TraceHandler::TraceHandler(Trace *trace, QObject *sender, int depth, QList<QMetaMethod> signalList,
                           bool spied)
    : QObject(trace),
      m_trace(trace),
      m_sender(sender),
      m_depth(depth),
      m_spied(spied),
      m_signals(std::move(signalList)),
      m_brief(describeBrief(sender)),
      m_id(idFor(sender))
{
    QList<QByteArray> names;
    for (const QMetaMethod &m : std::as_const(m_signals))
        names << m.name();
    m_meta = SlotMetaObject::get(names);
    const int offset = m_meta->methodOffset();
    for (int i = 0; i < m_signals.size(); ++i) {
        if (const QMetaObject::Connection c =
                    QMetaObject::connect(sender, m_signals.at(i).methodIndex(), this, offset + i,
                                         Qt::DirectConnection, nullptr)) {
            m_signalConnections << c;
            ++m_connections;
        }
    }
    m_senderThread = sender->thread();
    sender->installEventFilter(this);
}

int TraceHandler::qt_metacall(QMetaObject::Call call, int id, void **argv)
{
    id = QObject::qt_metacall(call, id, argv);
    if (id < 0)
        return id;
    const auto count = static_cast<int>(m_signals.size());
    if (call == QMetaObject::InvokeMetaMethod) {
        if (id < count)
            emitted(id, argv);
        id -= count;
    } else if (call == QMetaObject::RegisterMethodArgumentMetaType) {
        if (id < count)
            *static_cast<QMetaType *>(*argv) = QMetaType();
        id -= count;
    }
    return id;
}

bool TraceHandler::eventFilter(QObject *watched, QEvent *event)
{
    if (event->type() == QEvent::ThreadChange && watched == m_sender) {
        // The object is moving to another thread: Qt sends this on its old thread, this
        // handler's, just before it goes. Take the filter off now, where the filter list may
        // be written. Once the object is gone, its new thread reads the list on every event,
        // so retire() mustn't write it; and Qt would only warn about a filter of another
        // thread there.
        watched->removeEventFilter(this);
        m_senderThread = nullptr;
        return false;
    }
    if (event->type() == QEvent::ChildAdded && m_trace)
        m_trace->scheduleRescan(watched);
    return false;
}

void TraceHandler::emitted(int slot, void **argv)
{
    // With the callbacks, the connection is still made: some of Qt's code emits a signal
    // only while something is connected to it.
    if (m_spied)
        return;
    const SignalCapture::Guard guard;
    if (!guard.active())
        return;
    const QVariantList args = SignalCapture::arguments(m_signals.at(slot), argv);
    if (QThread::currentThread() == thread()) {
        if (m_trace)
            m_trace->record(this, m_signals.at(slot), args);
        return;
    }
    // A worker emitted a main-thread object's signal: count and describe it on the main thread.
    QMetaObject::invokeMethod(
            this,
            [this, slot, args] {
                if (m_trace)
                    m_trace->record(this, m_signals.at(slot), args);
            },
            Qt::QueuedConnection);
}

void TraceHandler::record(const QMetaMethod &signal, const QVariantList &args, qint64 number,
                          qint64 in)
{
    if (m_trace)
        m_trace->record(this, signal, args, number, in);
}

/// @brief How many signals @p mo declares itself, not counting its base classes'.
int ownSignalCount(const QMetaObject *mo)
{
    int count = 0;
    for (int i = mo->methodOffset(); i < mo->methodCount(); ++i) {
        if (mo->method(i).methodType() == QMetaMethod::Signal)
            ++count;
    }
    return count;
}

/// @brief @p signal's index among all the signals of its class and its base classes, as
///        Qt's QMetaObject::activate() counts them: each class's signals come first among
///        its methods.
int signalIndexOf(const QMetaMethod &signal)
{
    const QMetaObject *owner = signal.enclosingMetaObject();
    int index = signal.methodIndex() - owner->methodOffset();
    for (const QMetaObject *base = owner->superClass(); base; base = base->superClass())
        index += ownSignalCount(base);
    return index;
}

QHash<int, int> TraceHandler::slotsBySignalIndex() const
{
    QHash<int, int> slotOf;
    for (int i = 0; i < m_signals.size(); ++i)
        slotOf.insert(signalIndexOf(m_signals.at(i)), i);
    return slotOf;
}

/// @brief A traced emission under way on this thread.
struct SpyFrame
{
    QObject *sender = nullptr; ///< Whose signal.
    int signalIndex = -1; ///< Which.
    quint64 epoch = 0; ///< SpyRegistry::epoch when it began.
    /// @brief Its number in each trace that recorded it.
    QVarLengthArray<std::pair<const TraceCounter *, qint64>, 2> numbers;
};

/// @brief This thread's traced emissions under way, innermost last.
std::vector<SpyFrame> &spyStack()
{
    thread_local std::vector<SpyFrame> stack;
    return stack;
}

/// @brief The number, in @p trace, of the innermost emission of @p stack below @p below
///        that @p trace recorded in @p epoch; 0 if none.
qint64 enclosingEmission(const std::vector<SpyFrame> &stack, std::size_t below,
                         const TraceCounter *trace, quint64 epoch)
{
    for (std::size_t i = below; i-- > 0;) {
        const SpyFrame &frame = stack.at(i);
        if (frame.epoch != epoch)
            break;
        for (const auto &[counter, number] : frame.numbers) {
            if (counter == trace)
                return number;
        }
    }
    return 0;
}

/// @brief An emission QML's call began (design 0095), whose begin callback, next on this
///        thread, is the same emission again.
struct PendingBegin
{
    QObject *sender = nullptr; ///< Whose signal; nullptr if none is pending.
    int signalIndex = -1; ///< Which.
};

/// @brief This thread's pending begin.
PendingBegin &pendingBegin()
{
    thread_local PendingBegin pending;
    return pending;
}

/// @brief Takes this thread's pending begin, if any. @return Whether it is @p sender's
///        @p signalIndex: the begin callback of an emission QML's call began already.
///
/// The callback after QML's call is that emission's begin, unless the set was installed
/// after QMetaObject::activate() looked for it: then the emission has no begin or end
/// callback, and its frame, on top of the stack, is dropped here.
bool takePending(const QObject *sender, int signalIndex)
{
    PendingBegin &pending = pendingBegin();
    if (!pending.sender)
        return false;
    const PendingBegin was = std::exchange(pending, { });
    if (was.sender == sender && was.signalIndex == signalIndex)
        return true;
    std::vector<SpyFrame> &stack = spyStack();
    if (!stack.empty() && stack.back().sender == was.sender
        && stack.back().signalIndex == was.signalIndex) {
        stack.pop_back();
    }
    return false;
}

/// @brief Records the beginning of an emission in the traces that follow it.
/// @return Whether it pushed a frame on this thread's stack.
// Qt's argv: it can't be const.
// NOLINTNEXTLINE(misc-const-correctness)
bool beginEmission(QObject *sender, int signalIndex, void **argv)
{
    SpyRegistry &registry = SpyRegistry::get();
    /// One trace that follows this signal.
    struct Hit
    {
        std::shared_ptr<TraceCounter> trace;
        QPointer<TraceHandler> handler;
        QMetaMethod signal;
        QThread *thread = nullptr;
    };
    QVarLengthArray<Hit, 2> hits;
    const quint64 epoch = registry.epoch.load(std::memory_order_acquire);
    {
        const std::shared_lock lock(registry.lock);
        const auto it = registry.targets.constFind(sender);
        if (it == registry.targets.cend())
            return false;
        for (const SpyTarget &target : *it) {
            const auto slot = target.slotOf.constFind(signalIndex);
            if (slot == target.slotOf.cend() || target.trace->ended.load())
                continue;
            // The handler is alive while it is in the registry: a QPointer made now is
            // safe, and tells later whether it still is.
            hits.append({ target.trace, target.handler, target.handler->signalAt(*slot),
                          target.handler->thread() });
        }
    }
    if (hits.isEmpty())
        return false;
    std::vector<SpyFrame> &stack = spyStack();
    while (!stack.empty() && stack.back().epoch != epoch)
        stack.pop_back(); // left by an earlier installation, removed mid-emission
    const std::size_t at = stack.size();
    stack.push_back({ sender, signalIndex, epoch, { } });
    const SignalCapture::Guard guard;
    if (!guard.active())
        return true; // emitted by Sonde's own recording
    for (const Hit &hit : hits) {
        const qint64 number = ++hit.trace->emissions;
        const qint64 in = enclosingEmission(stack, at, hit.trace.get(), epoch);
        stack.at(at).numbers.append({ hit.trace.get(), number });
        const QVariantList args = SignalCapture::arguments(hit.signal, argv);
        if (QThread::currentThread() == hit.thread) {
            if (hit.handler)
                hit.handler->record(hit.signal, args, number, in);
            continue;
        }
        // A worker emitted a main-thread object's signal: record it on the main thread.
        if (QCoreApplication *app = QCoreApplication::instance()) {
            QMetaObject::invokeMethod(
                    app,
                    [handler = hit.handler, signal = hit.signal, args, number, in] {
                        if (handler)
                            handler->record(signal, args, number, in);
                    },
                    Qt::QueuedConnection);
        }
    }
    return true;
}

/// @brief Qt's begin callback: before the first slot of every emission in the process.
// Qt's BeginCallback: its parameters can't be const.
// NOLINTNEXTLINE(misc-const-correctness)
void signalBegin(QObject *sender, int signalIndex, void **argv)
{
    if (takePending(sender, signalIndex))
        return; // QML's call began it (design 0095)
    beginEmission(sender, signalIndex, argv);
}

/// @brief Qt's end callback: after the last slot of every emission in the process.
// Qt's EndCallback: its parameter can't be const.
// NOLINTNEXTLINE(misc-const-correctness)
void signalEnd(QObject *sender, int signalIndex)
{
    takePending(nullptr, -1); // an abandoned one: see takePending()
    std::vector<SpyFrame> &stack = spyStack();
    if (!stack.empty() && stack.back().sender == sender && stack.back().signalIndex == signalIndex)
        stack.pop_back();
}

/// @brief Sonde's set: Qt keeps a pointer to it, so it never moves.
SignalSpyCallbacks *spyCallbacks()
{
    static SignalSpyCallbacks set{ &signalBegin, nullptr, &signalEnd, nullptr };
    return &set;
}

/// @brief The set Sonde leaves when its last trace ends: no callbacks.
///
/// Never nullptr: QMetaObject::activate() reads the set once to choose to call the
/// callbacks, and doActivate() reads it again later, after QtCore's call into QML, and
/// uses it without checking it for null. A set taken away in between, by a trace that
/// ended inside a QML handler or on another thread, crashed Qt. Qt checks each callback
/// for null, so this set does nothing.
SignalSpyCallbacks *inertCallbacks()
{
    static SignalSpyCallbacks set{ nullptr, nullptr, nullptr, nullptr };
    return &set;
}

/// @brief QML's own call, which the wrapper replaced; written on the main thread only.
std::atomic<DeclarativeSignalEmitted> &qmlCall()
{
    static std::atomic<DeclarativeSignalEmitted> call{ nullptr };
    return call;
}

/// @brief Sonde's wrapper of QtCore's call into QML (design 0095): begins the emission
///        before QML runs its handlers and bindings, so what they emit is nested inside it.
// QtCore's DeclarativeSignalEmitted: its parameters can't be const.
// NOLINTNEXTLINE(misc-const-correctness)
void qmlSignalEmitted(QAbstractDeclarativeData *data, QObject *sender, int signalIndex, void **argv)
{
    bool begun = false;
    if (signalSpyCallbackSet()->load(std::memory_order_acquire) == spyCallbacks()) {
        takePending(nullptr, -1);
        begun = beginEmission(sender, signalIndex, argv);
    }
    if (const DeclarativeSignalEmitted qml = qmlCall().load(std::memory_order_acquire))
        qml(data, sender, signalIndex, argv);
    if (begun)
        pendingBegin() = { sender, signalIndex };
}

/// @brief Wraps QtCore's call into QML, once QtQml has set it (design 0095). Main thread.
///
/// Never taken out: with no trace, the wrapper calls QML's function at once. Another tool's
/// function there is left alone, since it may call Sonde's in turn; QtQml's own, put back,
/// is wrapped again.
void wrapQmlCall()
{
    DeclarativeSignalEmitted *const call = declarativeSignalEmitted();
    if (!call)
        return;
    // A plain read and write, as QtQml's own (design 0095, section 4).
    const DeclarativeSignalEmitted current = *call;
    const DeclarativeSignalEmitted wrapped = qmlCall().load(std::memory_order_acquire);
    if (!current || current == &qmlSignalEmitted || (wrapped && current != wrapped))
        return;
    qmlCall().store(current, std::memory_order_release);
    *call = &qmlSignalEmitted;
}

QString SpyRegistry::acquire()
{
    if (m_users > 0) {
        ++m_users;
        return { };
    }
    std::atomic<SignalSpyCallbacks *> *installed = signalSpyCallbackSet();
    if (!installed)
        return QStringLiteral("this Qt doesn't export its signal-spy callbacks");
    epoch.fetch_add(1, std::memory_order_acq_rel);
    // Free when nothing is installed, or Sonde's inert set is (left by an earlier trace).
    SignalSpyCallbacks *free = installed->load(std::memory_order_acquire);
    if ((free != nullptr && free != inertCallbacks())
        || !installed->compare_exchange_strong(free, spyCallbacks(), std::memory_order_acq_rel)) {
        return QStringLiteral("another tool holds Qt's signal-spy callbacks");
    }
    m_users = 1;
    wrapQmlCall();
    return { };
}

void SpyRegistry::release()
{
    if (m_users == 0)
        return;
    --m_users;
    if (m_users > 0)
        return;
    // Not nullptr, which Qt may still be about to use: see inertCallbacks().
    if (std::atomic<SignalSpyCallbacks *> *installed = signalSpyCallbackSet()) {
        SignalSpyCallbacks *ours = spyCallbacks();
        installed->compare_exchange_strong(ours, inertCallbacks(), std::memory_order_acq_rel);
    }
}

void SpyRegistry::add(QObject *sender, SpyTarget target)
{
    const std::unique_lock locker(lock);
    auto it = targets.find(sender);
    if (it == targets.end())
        it = targets.insert(sender, { });
    it->append(std::move(target));
}

void SpyRegistry::remove(const TraceCounter *trace, QObject *sender)
{
    const std::unique_lock locker(lock);
    const auto drop = [trace](QList<SpyTarget> &list) {
        list.removeIf([trace](const SpyTarget &t) { return t.trace.get() == trace; });
    };
    if (sender) {
        const auto it = targets.find(sender);
        if (it != targets.end()) {
            drop(*it);
            if (it->isEmpty())
                targets.erase(it);
        }
        return;
    }
    for (auto it = targets.begin(); it != targets.end();) {
        drop(*it);
        it = it->isEmpty() ? targets.erase(it) : std::next(it);
    }
}

/// @brief The traces: running ones, and the summaries of recent ones.
struct Traces
{
    QPointer<EventSource> events; ///< The "signals" source; parent of the traces.
    QMap<int, QPointer<Trace>> active; ///< Running traces by id.
    QMap<int, TraceSummary> ended; ///< Summaries of the last kKeptEnded traces.
    int nextId = 1; ///< Id of the next trace.

    /// @brief Moves trace @p id to the ended ones.
    void finished(int id, const TraceSummary &summary)
    {
        active.remove(id);
        ended.insert(id, summary);
        while (ended.size() > kKeptEnded)
            ended.erase(ended.begin());
    }
};

/// @brief Compiles @p pattern for option @p name. @return An error message, or nothing.
QString compile(const QJsonObject &args, const QString &name, QRegularExpression *out)
{
    const QString pattern = args.value(name).toString();
    if (pattern.isEmpty())
        return { };
    *out = QRegularExpression(pattern);
    if (!out->isValid()) {
        return QStringLiteral("'%1' is not a valid regular expression: %2")
                .arg(name, out->errorString());
    }
    return { };
}

/// @brief The signal_trace_start tool.
ToolResult signalTrace(Server &server, const std::shared_ptr<Traces> &traces,
                       const QJsonObject &args)
{
    if (!traces->events) {
        return ToolResult::error(
                QStringLiteral("The '%1' event source was removed").arg(kSourceName));
    }
    if (traces->active.size() >= kMaxTraces) {
        QStringList ids;
        for (const int id : traces->active.keys())
            ids << QString::number(id);
        return ToolResult::error(QStringLiteral("Too many traces running (limit %1): %2. End one "
                                                "with signal_trace_stop.")
                                         .arg(kMaxTraces)
                                         .arg(ids.join(QStringLiteral(", "))));
    }
    TraceOptions options;
    const QString spec = args.value(QStringLiteral("object")).toString();
    if (spec != QLatin1String("all")) {
        const auto root = find(spec);
        if (!root)
            return ToolResult::error(root.error().message);
        options.root = *root;
    }
    if (args.contains(QStringLiteral("depth")))
        options.maxDepth = std::max(0, args.value(QStringLiteral("depth")).toInt());
    for (const auto &[name, re] : { std::pair{ QStringLiteral("signals"), &options.include },
                                    std::pair{ QStringLiteral("exclude"), &options.exclude } }) {
        const QString error = compile(args, name, re);
        if (!error.isEmpty())
            return ToolResult::error(error);
    }
    const double requested = args.value(QStringLiteral("durationMs")).toDouble(kDefaultDurationMs);
    options.durationMs = static_cast<int>(std::clamp<double>(requested, 1, kMaxDurationMs));
    options.id = traces->nextId++;

    auto *trace = new Trace(
            options, traces->events,
            [weak = std::weak_ptr<Traces>(traces)](Trace *ended, const TraceSummary &summary) {
                if (const auto ts = weak.lock())
                    ts->finished(ended->id(), summary);
            });
    traces->active.insert(options.id, trace);
    trace->start();

    QStringList leftOut;
    if (trace->otherThreadCount() > 0) {
        leftOut << QStringLiteral("%1 object(s) in other threads").arg(trace->otherThreadCount());
    }
    if (trace->overLimitCount() > 0) {
        leftOut << QStringLiteral("%1 object(s) past the limits (%2 objects, %3 connections): "
                                  "narrow the subtree, or set depth or signals")
                           .arg(trace->overLimitCount())
                           .arg(kMaxObjects)
                           .arg(kMaxConnections);
    }
    const quint64 last = ServerPrivate::get(&server)->lastSequence();
    QString text = QStringLiteral("Trace %1: %2 signal(s) of %3 object(s). Act now; each "
                                  "emission becomes an event from source '%4'. Then call "
                                  "signal_trace_stop with trace=%1 for a summary, or "
                                  "event_read with sources=['%4'] and sinceSequence=%5 for "
                                  "the emissions. It ends by itself after %6 ms.")
                           .arg(options.id)
                           .arg(trace->connectionCount())
                           .arg(trace->objectCount())
                           .arg(kSourceName)
                           .arg(last)
                           .arg(options.durationMs);
    text += trace->spied()
            ? QStringLiteral("\nOrder: as signals began, each under the one it happened inside.")
            : QStringLiteral("\nOrder: as the trace heard them (%1).").arg(trace->heardWhy());
    if (!leftOut.isEmpty())
        text += QStringLiteral("\nLeft out: ") + leftOut.join(QStringLiteral("; "));
    if (requested > kMaxDurationMs)
        text += QStringLiteral("\ndurationMs was limited to %1.").arg(kMaxDurationMs);
    return ToolResult::structured(
                   { { QStringLiteral("trace"), options.id },
                     { QStringLiteral("objects"), trace->objectCount() },
                     { QStringLiteral("connections"), trace->connectionCount() },
                     { QStringLiteral("otherThreads"), trace->otherThreadCount() },
                     { QStringLiteral("overLimit"), trace->overLimitCount() },
                     { QStringLiteral("durationMs"), options.durationMs },
                     { QStringLiteral("order"),
                       trace->spied() ? QStringLiteral("began") : QStringLiteral("heard") },
                     { QStringLiteral("lastSequence"), static_cast<qint64>(last) } })
            .setMessage(text);
}

/// @brief The signal_trace_stop tool.
ToolResult signalTraceStop(const std::shared_ptr<Traces> &traces, const QJsonObject &args)
{
    const int id = args.value(QStringLiteral("trace")).toInt();
    if (const QPointer<Trace> trace = traces->active.value(id); trace)
        trace->end(QStringLiteral("stopped"));
    if (traces->ended.contains(id)) {
        const TraceSummary summary = traces->ended.value(id);
        return ToolResult::structured(summary.json).setMessage(summary.message);
    }
    QStringList known;
    for (const int active : traces->active.keys())
        known << QStringLiteral("%1 (running)").arg(active);
    for (const int ended : traces->ended.keys())
        known << QStringLiteral("%1 (ended)").arg(ended);
    return ToolResult::error(QStringLiteral("No trace %1. Traces: %2")
                                     .arg(id)
                                     .arg(known.isEmpty() ? QStringLiteral("none")
                                                          : known.join(QStringLiteral(", "))));
}

} // namespace

void installSignalTraceTools(Server &server, EventSource *events)
{
    const auto traces = std::make_shared<Traces>();
    traces->events = events;

    ToolDefinition trace;
    trace.name = QStringLiteral("signal_trace_start");
    trace.profile = ToolProfile::Observe;
    trace.title = QStringLiteral("Trace signals");
    trace.description = QStringLiteral(
            "Record every signal an object and the objects below it emit, without naming them "
            "first: to see what fires when you act.");
    trace.inputSchema = Schema::object(
            {
                    { QStringLiteral("object"),
                      Schema::property(JsonType::String,
                                       QStringLiteral("Object spec of the root, or 'all'.")) },
                    { QStringLiteral("depth"),
                      Schema::property(JsonType::Integer,
                                       QStringLiteral("How many levels below the root.")) },
                    { QStringLiteral("signals"),
                      Schema::property(JsonType::String,
                                       QStringLiteral("Only signals whose name matches this "
                                                      "regular expression, e.g. "
                                                      "'clicked|.*Changed'.")) },
                    { QStringLiteral("exclude"),
                      Schema::property(JsonType::String,
                                       QStringLiteral("Leave out signals whose name matches "
                                                      "this regular expression.")) },
                    { QStringLiteral("durationMs"),
                      Schema::property(JsonType::Integer,
                                       QStringLiteral("Ends by itself after this.")) },
            },
            { QStringLiteral("object") });
    server.addTool(trace, [&server, traces](const QJsonObject &args) {
        return signalTrace(server, traces, args);
    });

    ToolDefinition stop;
    stop.name = QStringLiteral("signal_trace_stop");
    stop.profile = ToolProfile::Observe;
    stop.title = QStringLiteral("Stop a signal trace");
    stop.description = QStringLiteral(
            "End a trace and return its summary: each signal that fired, by object, with its "
            "count and its first and last emission, in order.");
    stop.inputSchema = Schema::object(
            { { QStringLiteral("trace"),
                Schema::property(JsonType::Integer,
                                 QStringLiteral("Trace id from signal_trace_start.")) } },
            { QStringLiteral("trace") });
    server.addTool(stop,
                   [traces](const QJsonObject &args) { return signalTraceStop(traces, args); });
}

} // namespace Sonde
