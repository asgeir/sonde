/// @file signaltrace.cpp
/// @brief signal_trace_start / signal_trace_stop: every signal a subtree emits during an action
///        (design 0021), and the slots each signal ran (design 0103), for traces and watches.

#include "objectnames_p.h"
#include "eventfilters_p.h"
#include "server_p.h"
#include "connections_p.h"
#include "signalcapture_p.h"
#include "signalspy_p.h"
#include "stackcapture_p.h"
#include "standin_p.h"

#include <sonde/eventsource.h>
#include <sonde/objecttree.h>
#include <sonde/schema.h>

#include <QtCore/QCoreApplication>
#include <QtCore/QElapsedTimer>
#include <QtCore/QEvent>
#include <QtCore/QHash>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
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
#include <deque>
#include <functional>
#include <map>
#include <set>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <tuple>
#include <utility>
#include <vector>

namespace Sonde {

using namespace ObjectTree;
using Detail::declarativeSignalEmitted;
using Detail::DeclarativeSignalEmitted;
using Detail::isVirtualMemberFunction;
using Detail::MemberFunctionWords;
using Detail::MetaCallFields;
using Detail::metaCallVtables;
using Detail::readMemberFunction;
using Detail::readMetaCall;
using Detail::SignalSpyCallbacks;
using Detail::signalSpyCallbackSet;
using Detail::SlotObjectLayout;
using Detail::vtableOf;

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

// Design 0103: the slots each signal ran.
/// @brief Most emissions of one signal kept for tying queued deliveries to them by order.
constexpr int kKeptEmissions = 1024;
/// @brief Most records a trace or watch makes of what it follows across queued hops.
constexpr int kMaxFollowed = 200;
/// @brief Most queued hops followed from a traced emission.
constexpr int kMaxHops = 3;
/// @brief Most deliveries a watch records as events over its life.
constexpr int kMaxWatchDeliveries = 500;
/// @brief Most (receiver, slot) rows in a summary.
constexpr int kMaxSlotRows = 200;
/// @brief Most connections named for one signal's deliveries not seen (design 0126, D4).
constexpr int kMaxUnseenNamed = 5;
/// @brief The line Sonde adds wherever slots are recorded: what it can't see.
constexpr QLatin1StringView kDirectFunctorGap(
        "Direct connections to member-function pointers and lambdas aren't seen; what "
        "they emit is.");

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

/// @brief What design 0103 adds to an emission's event, with `slots`.
struct EmissionExtra
{
    double at = -1; ///< When it began, in ms since the trace started; -1 without `slots`.
    QString thread; ///< The emitting thread's name.
};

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
    ~TraceHandler() override { releaseOwn(); }

    /// @brief The SlotMetaObject.
    const QMetaObject *metaObject() const override { return m_meta; }
    /// @brief Calls of the slots go to emitted(); everything else to QObject.
    int qt_metacall(QMetaObject::Call call, int id, void **argv) override;
    /// @brief Notices children being added to the sender.
    bool eventFilter(QObject *watched, QEvent *event) override;

    /// @brief The traced object.
    QObject *traced() const { return m_sender.data(); }
    /// @brief A request for the connections of the traced object (design 0126), copied from
    ///        the handler's own guard: not read if the object moved to another thread.
    Detail::ConnectionRequest connectionRequest() const
    {
        Detail::ConnectionRequest request;
        request.sender = m_sender;
        request.thread = m_senderThread;
        if (!m_senderThread)
            request.why = QStringLiteral("it moved to another thread");
        return request;
    }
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
    ///        (0 for none), with what @p extra adds (design 0103). Main thread only.
    void record(const QMetaMethod &signal, const QVariantList &args, qint64 number, qint64 in,
                const EmissionExtra &extra);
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
        releaseOwn();
        if (m_senderThread == QThread::currentThread() && m_sender)
            m_sender->removeEventFilter(this);
        setParent(nullptr); // outlives the trace
    }

private:
    /// @brief One emission of signal @p slot, whose arguments are argv[1..n].
    void emitted(int slot, void **argv);
    /// @brief Takes its connections out of the count of Sonde's own (design 0103), once.
    void releaseOwn()
    {
        for (const int index : std::as_const(m_ownIndexes)) {
            SlotRecording::ownConnection(m_senderKey, index, -1);
            SlotRecording::ownReceiver(this, -1);
        }
        m_ownIndexes.clear();
    }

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
    const QObject *m_senderKey = nullptr; ///< The sender, as a key only.
    QList<int> m_ownIndexes; ///< The signal indexes connected, while counted as Sonde's own.
};

// --- Qt's signal-spy callbacks (design 0086) -----------------------------------

class SlotLog;

/// @brief What a trace (or a watch that records slots) shares with the callbacks, which run
///        on any thread.
struct TraceCounter
{
    std::atomic<qint64> emissions{ 0 }; ///< Emissions (and deliveries) numbered so far.
    std::atomic<bool> ended{ false }; ///< Set as the trace ends: nothing more is numbered.
    /// @brief Emissions and deliveries recorded as events, shared by both (design 0103).
    std::atomic<qint64> recorded{ 0 };
    std::atomic<qint64> deliveries{ 0 }; ///< Of the numbers, those given to deliveries.
    /// @brief Records the slots, with `slots`; set before the counter is shared, and kept.
    std::shared_ptr<SlotLog> slotLog;
};

/// @brief One traced object of one trace, as the callbacks look it up.
struct SpyTarget
{
    /// @brief Why the callbacks look at the object.
    enum class Kind : quint8 {
        Traced, ///< In a trace's subtree: its handler records the emissions.
        Watched, ///< A watch's object, with `slots`: its watcher records the emissions.
        Followed, ///< Reached across a queued hop (design 0103, section 5).
    };
    std::shared_ptr<TraceCounter> trace; ///< The trace's counter.
    TraceHandler *handler = nullptr; ///< Traced: alive while it is in the registry.
    QHash<int, int> slotOf; ///< The handler's slot (or an index into methods), by signal index.
    Kind kind = Kind::Traced; ///< Why it is here.
    QList<QMetaMethod> methods; ///< Watched and followed: the signals, as slotOf indexes them.
    /// @brief Followed: Sonde's connection to the object's destroyed(), which ~QObject
    ///        emits only when something is connected to it.
    QMetaObject::Connection gone;
};

/// @brief An object's signal, as the slot records key it: the object and the signal's index.
using SignalKey = std::pair<const QObject *, int>;

/// @brief The objects the callbacks look for, and whether Sonde's set is installed.
///
/// Traces start and end on the main thread, which alone writes the targets of traced and
/// watched objects; the callbacks read, on every thread, and add and drop followed ones.
/// A handler leaves the registry before it can be deleted.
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
    /// @brief A trace or watch starts recording slots: the set with the slot callbacks is
    ///        installed instead, while any does (design 0103). Main thread.
    void addSlotUser();
    /// @brief It stops. Main thread.
    void removeSlotUser();
    /// @brief Adds @p target, for the emissions of @p sender.
    void add(QObject *sender, SpyTarget target);
    /// @brief Removes @p trace's targets: all, or those of @p sender only.
    void remove(const TraceCounter *trace, QObject *sender = nullptr);
    /// @brief Follows @p signal (index @p signalIndex) of @p sender for @p trace, from any
    ///        thread (design 0103, section 5).
    void addFollowed(QObject *sender, const std::shared_ptr<TraceCounter> &trace, int signalIndex,
                     const QMetaMethod &signal);
    /// @brief Drops the watched and followed targets of @p sender, whose destroyed() began
    ///        on its thread: Sonde holds no connection to it that would tell it otherwise.
    void dropUntraced(const QObject *sender);
    /// @brief Counts one of Sonde's own connections to @p key fewer, under the lock.
    void dropOwn(const SignalKey &key);

    /// Guards targets and own. Not a QReadWriteLock: signalBegin() reads it on every emission
    /// in the process, from every thread, and Qt's contended path allocates from a lock-free
    /// free list that ThreadSanitizer reports racing with itself (seen in the threaded chaos
    /// run).
    std::shared_mutex lock;
    QHash<QObject *, QList<SpyTarget>> targets; ///< By sender.
    /// @brief Sonde's own connections to each signal (traces' and watches'), which the
    ///        count of connections leaves out (design 0103, section 8).
    QHash<SignalKey, int> own;
    /// @brief Sonde's own receivers of those connections, by how many each has (design 0125).
    QHash<const QObject *, int> ownReceivers;
    /// @brief Counts installations, so a callback can tell its thread's stack of emissions
    ///        from one left over from an earlier one (a set removed mid-emission).
    std::atomic<quint64> epoch{ 0 };

private:
    SpyRegistry() = default;
    int m_users = 0; ///< Traces using the callbacks. Main thread only.
    int m_slotUsers = 0; ///< Traces and watches recording slots. Main thread only.
};

/// @brief How many traces and watches record slots now (design 0103). Every callback reads
///        it first; only the main thread writes it.
std::atomic<int> &slotRecorders()
{
    static std::atomic<int> count{ 0 };
    return count;
}

/// @brief This thread's name, as the slot records give it: its QThread's object name,
///        "main", or "thread N" in the order Sonde first saw them (design 0103, section 7).
QString currentThreadName()
{
    // Not cached once this thread's thread_local objects are gone (see spyStack()).
    thread_local bool gone = false;
    struct Name
    {
        Name() = default;
        Q_DISABLE_COPY_MOVE(Name)
        ~Name() { gone = true; }
        QString text; ///< The name.
    };
    if (gone)
        return QThread::isMainThread() ? QStringLiteral("main") : QStringLiteral("a thread ending");
    thread_local Name cached;
    QString &name = cached.text;
    if (name.isEmpty()) {
        if (QThread::isMainThread()) {
            name = QStringLiteral("main");
        } else {
            // The QThread's name is set once, before it starts (as threadOf() assumes).
            const QThread *thread = QThread::currentThread();
            name = thread ? thread->objectName() : QString();
            if (name.isEmpty()) {
                static std::atomic<int> next{ 1 };
                name = QStringLiteral("thread %1").arg(next.fetch_add(1));
            }
        }
    }
    return name;
}

/// @brief @p object, described on whatever thread this is: briefly on the main thread, else
///        from its id, class and name, with its thread (design 0103, section 7).
QString describeAnywhere(const QObject *object)
{
    if (QThread::isMainThread() && object->thread() == QThread::currentThread())
        return describeBrief(object);
    QString s = idFor(object) + QLatin1Char(' ')
            + QString::fromLatin1(object->metaObject()->className());
    // Another thread's object, by its name's copy (design 0119).
    if (const QString name = Detail::nameOf(object); !name.isEmpty())
        s += QLatin1Char('#') + name;
    return s;
}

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

// --- What the slots ran (design 0103) ------------------------------------------

/// @brief One of the order lines: an emission or a delivery.
struct OrderLine
{
    qint64 number = 0; ///< Its number.
    qint64 parent = 0; ///< What caused it: an emission's `in`, a delivery's `from`; 0 if none.
    QString text; ///< As its event says it.
    QString thread; ///< Its thread; empty without `slots`.
    double at = -1; ///< When it began, in ms since the trace started; -1 without `slots`.
    double ms = -1; ///< How long a delivery took; -1 for an emission.
};

/// @brief One delivery, as the callbacks saw it begin: what is known before the slot runs.
struct DeliveryStart
{
    qint64 number = 0; ///< Its number.
    qint64 from = 0; ///< The emission that caused it, or 0 when it isn't tied.
    qint64 in = 0; ///< What it ran inside on its thread, or 0.
    int hops = 0; ///< Queued hops crossed from the traced emission.
    bool followed = false; ///< Caused by a followed emission: counts against that budget.
    SignalKey signal; ///< The signal that caused it.
    QString objectId; ///< The receiver's id.
    QString description; ///< The receiver, described.
    QString slot; ///< The method's signature; empty for a function.
    QJsonValue function; ///< For a function: its name, or its module and offset.
    QString connection; ///< direct, queued, blocking or qml.
    QString thread; ///< The delivering thread's name.
    QString uncertain; ///< Why the tie may be wrong (section 4), or empty.
    QString note; ///< Why `from` is null, or empty.
    qint64 startNs = 0; ///< When it began, on the log's clock.
};

/// @brief A signal with deliveries not seen (design 0126).
struct UnseenSignal
{
    SignalKey signal; ///< Sender, as a key, and signal index.
    QString objectId; ///< The sender's id.
    QString signature; ///< The signal's.
    qint64 unseen = 0; ///< Deliveries not seen.
};

/// @brief What identifies a delivery's callee: a slot's signature, else its function as
///        compact JSON, which 0113's naming makes the same for the same function.
QString calleeKey(const QString &slot, const QJsonValue &function)
{
    if (!slot.isEmpty())
        return slot;
    return function.isString()
            ? function.toString()
            : QString::fromUtf8(QJsonDocument(function.toObject()).toJson(QJsonDocument::Compact));
}

/// @brief What a queued delivery is tied to (design 0103, section 4).
struct Tie
{
    qint64 from = 0; ///< The emission, or 0.
    int hops = 0; ///< That emission's hops.
    bool recorded = false; ///< Whether that emission was recorded (or there is none).
    QString uncertain; ///< Why it may be wrong.
    QString note; ///< Why there is none.
};

/// @brief What the slot records keep of one signal of one object.
struct SignalSlots
{
    QString objectId; ///< The sender's id.
    QString signature; ///< The signal's.
    /// @brief The last kKeptEmissions emissions: number (0: not recorded) and hops.
    std::deque<std::pair<qint64, int>> kept;
    qint64 emitted = 0; ///< Emissions seen.
    QSet<Qt::HANDLE> threads; ///< The threads that emitted it.
    int connected = -1; ///< Connections at the last emission; -1 before the first.
    bool changed = false; ///< The connections changed between two of its emissions.
    qint64 connectedSum = 0; ///< Connections, summed over its emissions.
    QMap<QString, qint64> seen; ///< Deliveries tied to its emissions, by connection type.
    bool atMost = false; ///< What wasn't seen is an upper bound (section 8).

    /// @brief Connections not seen, summed over its emissions.
    qint64 unseen() const
    {
        qint64 seenAll = 0;
        for (const qint64 n : seen)
            seenAll += n;
        return std::max<qint64>(0, connectedSum - seenAll);
    }
};

/// @brief One (receiver, slot, connection) of the summary.
struct SlotRow
{
    QString objectId; ///< The receiver's id.
    QString description; ///< The receiver, described.
    QString slot; ///< Its slot, as the text says it.
    QJsonValue function; ///< For a function: as the events give it.
    QString connection; ///< direct, queued, blocking or qml.
    QString thread; ///< Where it ran last.
    qint64 count = 0; ///< Deliveries.
    qint64 first = 0; ///< Number of the first.
    qint64 last = 0; ///< Number of the last.
    qint64 recorded = 0; ///< Recorded as events.
    double ms = 0; ///< Time in it, summed.
};

/// @brief @p ns as milliseconds, to the microsecond.
double toMs(qint64 ns)
{
    // NOLINTNEXTLINE(bugprone-integer-division): whole µs, on purpose
    return static_cast<double>(ns / 1000) / 1000.0;
}

/// @brief How a delivery's slot reads in text: its signature, "QML handlers", or a function.
QString slotText(const QString &slot, const QJsonValue &function, const QString &connection)
{
    if (!slot.isEmpty())
        return slot;
    if (connection == QLatin1String("qml"))
        return QStringLiteral("QML handlers");
    if (function.isString())
        return QStringLiteral("(%1)").arg(function.toString());
    return QStringLiteral("(a function)");
}

/// @brief The slots one trace or watch recorded (design 0103). Any thread.
class SlotLog
{
public:
    /// @brief The log of trace (or, @p watch, watch) @p id, which reports through @p sink and
    ///        counts against @p counter's events. @p queuedWhy: why queued deliveries can't be
    ///        recorded, or empty.
    SlotLog(int id, bool watch, std::shared_ptr<SignalSink> sink, TraceCounter *counter,
            QString queuedWhy)
        : m_id(id),
          m_watch(watch),
          m_sink(std::move(sink)),
          m_counter(counter),
          m_queuedWhy(std::move(queuedWhy))
    {
        m_clock.start();
    }

    /// @brief Restarts the clock, as the trace starts.
    void start() { m_clock.start(); }
    /// @brief Now, on the log's clock.
    qint64 nowNs() const { return m_clock.nsecsElapsed(); }
    /// @brief Whether queued deliveries are recorded.
    bool queuedOn() const { return m_queuedWhy.isEmpty(); }
    /// @brief Why not, when they aren't.
    const QString &queuedWhy() const { return m_queuedWhy; }
    /// @brief Whether it is a watch's.
    bool isWatch() const { return m_watch; }

    /// @brief Notes emission @p number (0: not recorded) of @p key, with @p hops, for the
    ///        order ties. Its connections are counted later, by noteConnected().
    void noteEmission(const SignalKey &key, const QString &objectId, const QString &signature,
                      qint64 number, int hops)
    {
        const std::scoped_lock lock(m_mutex);
        // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-avoid-unchecked-container-access): inserts
        SignalSlots &s = m_signals[key];
        if (s.emitted == 0) {
            s.objectId = objectId;
            s.signature = signature;
        }
        ++s.emitted;
        s.kept.emplace_back(number, hops);
        if (s.kept.size() > static_cast<std::size_t>(kKeptEmissions))
            s.kept.pop_front();
        s.threads.insert(QThread::currentThreadId());
    }

    /// @brief Notes that an emission of @p key had @p connected connections, Sonde's left
    ///        out: counted as Sonde's own connection was called (design 0107).
    void noteConnected(const SignalKey &key, int connected)
    {
        const std::scoped_lock lock(m_mutex);
        // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-avoid-unchecked-container-access): inserts
        SignalSlots &s = m_signals[key];
        if (s.connected >= 0 && connected != s.connected) {
            s.changed = true;
            s.atMost = true;
        }
        s.connected = connected;
        s.connectedSum += connected;
    }

    /// @brief Notes that an emission of @p key ended without its connections counted, as
    ///        when Sonde's connection went during it: what wasn't seen is then at most.
    void noteUncounted(const SignalKey &key)
    {
        const std::scoped_lock lock(m_mutex);
        if (const auto it = m_signals.find(key); it != m_signals.end())
            it->atMost = true;
    }

    /// @brief Ties the next delivery of the connection (@p key, @p receiver, @p slot) to its
    ///        emission by order (design 0103, section 4).
    Tie tieQueued(const SignalKey &key, const QObject *receiver, quintptr slot)
    {
        const std::scoped_lock lock(m_mutex);
        Tie tie;
        const qint64 n = ++m_delivered[{ key.first, key.second, receiver, slot }];
        const auto it = m_signals.find(key);
        if (it == m_signals.end() || n > it->emitted) {
            tie.note = QStringLiteral("emitted before the trace");
            if (it != m_signals.end())
                it->atMost = true;
            return tie;
        }
        const qint64 firstKept = it->emitted - static_cast<qint64>(it->kept.size()) + 1;
        if (n < firstKept) {
            tie.note = QStringLiteral("too far behind");
            it->atMost = true;
            return tie;
        }
        const auto &[number, hops] = it->kept.at(static_cast<std::size_t>(n - firstKept));
        tie.from = number;
        tie.hops = hops;
        tie.recorded = number > 0;
        if (it->threads.size() > 1) {
            tie.uncertain = QStringLiteral("emitted from %1 threads").arg(it->threads.size());
        } else if (it->changed) {
            tie.uncertain = QStringLiteral("connections changed");
        }
        return tie;
    }

    /// @brief Forgets @p sender, whose destroyed() began: an object made later at its
    ///        address starts afresh (section 5). Its counts stay for the summary.
    void forget(const QObject *sender)
    {
        const std::scoped_lock lock(m_mutex);
        for (auto it = m_signals.begin(); it != m_signals.end();) {
            if (it.key().first == sender) {
                m_gone.push_back(it.value());
                it = m_signals.erase(it);
            } else {
                ++it;
            }
        }
        for (auto it = m_delivered.begin(); it != m_delivered.end();) {
            it = std::get<0>(it->first) == sender ? m_delivered.erase(it) : std::next(it);
        }
    }

    /// @brief Takes one of the follow budget's records, or counts one past it.
    /// @return Whether there was one.
    bool takeFollowed()
    {
        const std::scoped_lock lock(m_mutex);
        return takeFollowedLocked();
    }

    /// @brief Counts a delivery or followed emission that isn't recorded: past a limit, or
    ///        past the hops.
    void countOnly()
    {
        const std::scoped_lock lock(m_mutex);
        ++m_notRecorded;
    }

    /// @brief Records delivery @p d, which ended at @p endNs: an event, unless past a limit.
    void recordDelivery(const DeliveryStart &d, qint64 endNs)
    {
        const SignalCapture::Guard guard;
        if (!guard.active())
            return; // inside Sonde's own recording
        const double ms = toMs(endNs - d.startNs);
        const QString slot = slotText(d.slot, d.function, d.connection);
        QString limitNote;
        bool emitIt = false;
        {
            const std::scoped_lock lock(m_mutex);
            emitIt = countDeliveryLocked(d, slot, ms, &limitNote);
        }
        if (emitIt) {
            emitEvent(lineText(d, slot),
                      m_watch ? QStringLiteral("delivery") : QStringLiteral("trace"),
                      deliveryData(d, ms));
        }
        if (!limitNote.isEmpty()) {
            emitEvent(limitNote, QStringLiteral("delivery"),
                      { { QStringLiteral("watch"), m_id }, { QStringLiteral("note"), limitNote } });
        }
    }

    /// @brief Counts delivery @p d of @p slot, which took @p ms, under the mutex.
    /// @return Whether it is recorded as an event; @p limitNote gets a watch's note on its
    ///         limit, the first time it is reached.
    bool countDeliveryLocked(const DeliveryStart &d, const QString &slot, double ms,
                             QString *limitNote)
    {
        const auto signal = m_signals.find(d.signal);
        if (signal != m_signals.end()) {
            if (d.from > 0) {
                // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-avoid-unchecked-container-access): inserts
                ++signal->seen[d.connection];
            }
            if (d.connection == QLatin1String("qml") || !d.uncertain.isEmpty()) {
                // Several QML handlers as one, or a tie that may be wrong (section 8).
                signal->atMost = true;
            }
        }
        // What was seen of the signal's connections, to tell which weren't (design 0126).
        std::set<std::pair<QString, QString>> &seenSlots = m_seenSlots[d.signal];
        seenSlots.insert({ d.objectId, calleeKey(d.slot, d.function) });
        seenSlots.insert({ d.objectId, QString() });
        const auto key = std::make_tuple(d.objectId, slot, d.connection);
        auto row = m_rowIndex.find(key);
        if (row == m_rowIndex.end()) {
            row = m_rowIndex.emplace(key, m_rows.size()).first;
            m_rows.push_back({ d.objectId, d.description, slot, d.function, d.connection, d.thread,
                               0, d.number, d.number, 0, 0 });
        }
        SlotRow &r = m_rows.at(row->second);
        ++r.count;
        r.first = std::min(r.first, d.number);
        r.last = std::max(r.last, d.number);
        r.ms += ms;
        r.thread = d.thread;
        if (!withinLimitsLocked(d, r)) {
            if (!d.followed || r.recorded >= kMaxRecordedPerSignal)
                ++m_notRecorded;
            if (m_watch && !m_saidLimit) {
                m_saidLimit = true;
                *limitNote = QStringLiteral("Watch %1 reached a limit on the slots it records "
                                            "(%2 deliveries, %3 per slot, %4 followed); "
                                            "past it, they are only counted.")
                                     .arg(m_id)
                                     .arg(kMaxWatchDeliveries)
                                     .arg(kMaxRecordedPerSignal)
                                     .arg(kMaxFollowed);
            }
            return false;
        }
        ++r.recorded;
        ++m_deliveriesRecorded;
        if (!m_watch && !d.followed)
            ++m_counter->recorded;
        addOrderLine({ d.number, d.from > 0 ? d.from : 0, lineText(d, slot), d.thread,
                       toMs(d.startNs), ms });
        return true;
    }

    /// @brief Whether delivery @p d, of row @p r, is within the limits, under the mutex.
    bool withinLimitsLocked(const DeliveryStart &d, const SlotRow &r)
    {
        if (r.recorded >= kMaxRecordedPerSignal)
            return false;
        if (d.followed)
            return takeFollowedLocked();
        if (m_watch)
            return m_deliveriesRecorded < kMaxWatchDeliveries;
        return m_counter->recorded.load() < kMaxRecorded;
    }

    /// @brief The data of delivery @p d's event, which took @p ms.
    QJsonObject deliveryData(const DeliveryStart &d, double ms) const
    {
        QJsonObject data{ { m_watch ? QStringLiteral("watch") : QStringLiteral("trace"), m_id },
                          { QStringLiteral("delivery"), d.number },
                          { QStringLiteral("from"),
                            d.from > 0 ? QJsonValue(d.from) : QJsonValue(QJsonValue::Null) },
                          { QStringLiteral("in"), d.in },
                          { QStringLiteral("object"), d.objectId },
                          { QStringLiteral("slot"),
                            d.slot.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(d.slot) },
                          { QStringLiteral("connection"), d.connection },
                          { QStringLiteral("thread"), d.thread },
                          { QStringLiteral("at"), toMs(d.startNs) },
                          { QStringLiteral("ms"), ms } };
        if (d.slot.isEmpty() && d.connection != QLatin1String("qml"))
            data.insert(QStringLiteral("function"), d.function);
        if (!d.uncertain.isEmpty())
            data.insert(QStringLiteral("uncertain"), d.uncertain);
        if (!d.note.isEmpty())
            data.insert(QStringLiteral("note"), d.note);
        return data;
    }

    /// @brief Records followed emission @p number of @p signal of @p sender (section 5),
    ///        inside @p in, on the emitting thread, where the caller holds the recording guard.
    void recordFollowedEmission(const QObject *sender, const QMetaMethod &signal,
                                const QVariantList &args, qint64 number, qint64 in)
    {
        const QString objectId = idFor(sender);
        const QString description = describeAnywhere(sender);
        const QString signature = QString::fromLatin1(signal.methodSignature());
        const double at = toMs(nowNs());
        bool emitIt = false;
        {
            const std::scoped_lock lock(m_mutex);
            const auto key = std::make_pair(objectId, signature);
            auto row = m_followedIndex.find(key);
            if (row == m_followedIndex.end()) {
                row = m_followedIndex.emplace(key, m_followedRows.size()).first;
                m_followedRows.push_back(
                        { description, objectId, signature, 0, number, number, 0 });
            }
            TraceRow &r = m_followedRows.at(row->second);
            ++r.count;
            r.first = std::min(r.first, number);
            r.last = std::max(r.last, number);
            emitIt = r.recorded < kMaxRecordedPerSignal && takeFollowedLocked();
            if (emitIt) {
                ++r.recorded;
            } else if (r.recorded >= kMaxRecordedPerSignal) {
                ++m_notRecorded;
            }
        }
        if (!emitIt)
            return;
        QStringList texts;
        const QJsonArray values = SignalCapture::toJson(args, &texts);
        const QString text = QStringLiteral("%1 %2(%3)")
                                     .arg(description, QString::fromLatin1(signal.name()),
                                          texts.join(QStringLiteral(", ")));
        const QString thread = currentThreadName();
        {
            const std::scoped_lock lock(m_mutex);
            addOrderLine({ number, in, text, thread, at, -1 });
        }
        QJsonObject data{ { m_watch ? QStringLiteral("watch") : QStringLiteral("trace"), m_id },
                          { QStringLiteral("emission"), number },
                          { QStringLiteral("object"), objectId },
                          { QStringLiteral("signal"), signature },
                          { QStringLiteral("arguments"), values },
                          { QStringLiteral("thread"), thread },
                          { QStringLiteral("at"), at },
                          { QStringLiteral("followed"), true } };
        if (in > 0)
            data.insert(QStringLiteral("in"), in);
        emitEvent(text, m_watch ? QString::fromLatin1(signal.name()) : QStringLiteral("trace"),
                  data);
    }

    /// @brief The (receiver, slot) rows, as JSON, at most kMaxSlotRows; @p lines gets each
    ///        as text.
    QJsonArray slotRows(QStringList *lines) const
    {
        const std::scoped_lock lock(m_mutex);
        QJsonArray rows;
        const auto shown = std::min<std::size_t>(m_rows.size(), kMaxSlotRows);
        for (std::size_t i = 0; i < shown; ++i) {
            const SlotRow &r = m_rows.at(i);
            const QString numbers = r.count == 1
                    ? QStringLiteral("#%1").arg(r.first)
                    : QStringLiteral("#%1..#%2").arg(r.first).arg(r.last);
            *lines << QStringLiteral("  %1x -> %2 %3 %4, %5, %6 ms (%7)")
                              .arg(r.count)
                              .arg(r.description, r.slot, r.connection, r.thread)
                              .arg(r.ms, 0, 'f', 2)
                              .arg(numbers);
            QJsonObject row{ { QStringLiteral("object"), r.objectId },
                             { QStringLiteral("description"), r.description },
                             { QStringLiteral("slot"), r.slot },
                             { QStringLiteral("connection"), r.connection },
                             { QStringLiteral("count"), r.count },
                             { QStringLiteral("first"), r.first },
                             { QStringLiteral("last"), r.last },
                             { QStringLiteral("thread"), r.thread },
                             { QStringLiteral("ms"), r.ms } };
            if (!r.function.isUndefined() && !r.function.isNull())
                row.insert(QStringLiteral("function"), r.function);
            rows.append(row);
        }
        if (m_rows.size() > shown) {
            *lines << QStringLiteral("  ... and %1 more slot(s); read the events for them")
                              .arg(m_rows.size() - shown);
        }
        return rows;
    }

    /// @brief What it kept of each signal, by (object id, signature), the destroyed included.
    QHash<std::pair<QString, QString>, SignalSlots> signalCounts() const
    {
        const std::scoped_lock lock(m_mutex);
        QHash<std::pair<QString, QString>, SignalSlots> counts;
        const auto add = [&counts](const SignalSlots &s) {
            // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-avoid-unchecked-container-access): inserts
            SignalSlots &c = counts[{ s.objectId, s.signature }];
            if (c.emitted == 0) {
                c = s;
                return;
            }
            c.emitted += s.emitted;
            c.connectedSum += s.connectedSum;
            c.connected = s.connected;
            c.atMost = c.atMost || s.atMost || s.changed;
            for (auto it = s.seen.cbegin(); it != s.seen.cend(); ++it) {
                // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-avoid-unchecked-container-access): inserts
                c.seen[it.key()] += it.value();
            }
        };
        for (const SignalSlots &s : m_gone)
            add(s);
        for (const SignalSlots &s : m_signals)
            add(s);
        return counts;
    }

    /// @brief The live signals with deliveries not seen (design 0126): by sender and signal,
    ///        with the object's id and the signal's signature.
    std::vector<UnseenSignal> unseenSignals() const
    {
        const std::scoped_lock lock(m_mutex);
        std::vector<UnseenSignal> out;
        for (auto it = m_signals.cbegin(); it != m_signals.cend(); ++it) {
            if (const qint64 unseen = it->unseen(); unseen > 0)
                out.push_back({ it.key(), it->objectId, it->signature, unseen });
        }
        return out;
    }
    /// @brief Whether a delivery of @p signal to @p receiverId was seen: of @p callee (a slot's
    ///        signature, or a function's key), or with @p callee empty, of any (design 0126).
    bool delivered(const SignalKey &signal, const QString &receiverId, const QString &callee) const
    {
        const std::scoped_lock lock(m_mutex);
        const auto it = m_seenSlots.find(signal);
        return it != m_seenSlots.end() && it->second.count({ receiverId, callee }) > 0;
    }

    /// @brief Its order lines: the lowest-numbered kMaxOrderLines.
    std::vector<OrderLine> orderLines() const
    {
        const std::scoped_lock lock(m_mutex);
        return m_order;
    }
    /// @brief The followed signals' rows.
    std::vector<TraceRow> followedRows() const
    {
        const std::scoped_lock lock(m_mutex);
        return m_followedRows;
    }
    /// @brief Deliveries recorded as events.
    qint64 deliveriesRecorded() const
    {
        const std::scoped_lock lock(m_mutex);
        return m_deliveriesRecorded;
    }
    /// @brief Deliveries and followed emissions only counted.
    qint64 notRecorded() const
    {
        const std::scoped_lock lock(m_mutex);
        return m_notRecorded;
    }
    /// @brief Records of what it followed.
    qint64 followed() const
    {
        const std::scoped_lock lock(m_mutex);
        return m_followed;
    }

private:
    /// @brief takeFollowed(), with the lock held.
    bool takeFollowedLocked()
    {
        if (m_followed >= kMaxFollowed) {
            ++m_notRecorded;
            return false;
        }
        ++m_followed;
        return true;
    }

    /// @brief Keeps @p line if it is among the kMaxOrderLines lowest numbers. Lock held.
    void addOrderLine(OrderLine line)
    {
        const auto at = std::lower_bound(
                m_order.begin(), m_order.end(), line.number,
                [](const OrderLine &l, qint64 number) { return l.number < number; });
        if (at == m_order.end() && m_order.size() >= static_cast<std::size_t>(kMaxOrderLines))
            return;
        m_order.insert(at, std::move(line));
        if (m_order.size() > static_cast<std::size_t>(kMaxOrderLines))
            m_order.pop_back();
    }

    /// @brief How delivery @p d reads, in its event and its order line.
    static QString lineText(const DeliveryStart &d, const QString &slot)
    {
        QString text = QStringLiteral("-> %1 %2 %3").arg(d.description, slot, d.connection);
        if (d.from > 0 && d.connection != QLatin1String("direct")
            && d.connection != QLatin1String("qml")) {
            text += QStringLiteral(" from #%1").arg(d.from);
        }
        if (!d.uncertain.isEmpty())
            text += QStringLiteral(" (uncertain: %1)").arg(d.uncertain);
        if (!d.note.isEmpty())
            text += QStringLiteral(" (%1)").arg(d.note);
        return text;
    }

    /// @brief Emits one event through the sink, while the source lives.
    void emitEvent(const QString &text, const QString &category, const QJsonObject &data)
    {
        const std::scoped_lock lock(m_sink->mutex);
        if (m_sink->events)
            m_sink->events->emitEvent(LogLevel::Info, text, category, data);
    }

    const int m_id; ///< The trace's or watch's id.
    const bool m_watch; ///< A watch's.
    const std::shared_ptr<SignalSink> m_sink; ///< Where its events go.
    TraceCounter *const m_counter; ///< Its trace's counter, which holds this log.
    const QString m_queuedWhy; ///< Why queued deliveries aren't recorded, or empty.
    QElapsedTimer m_clock; ///< Since the trace started; read from any thread.
    mutable std::mutex m_mutex; ///< Guards what follows.
    QHash<SignalKey, SignalSlots> m_signals; ///< By sender and signal.
    std::vector<SignalSlots> m_gone; ///< Of objects destroyed during it.
    /// @brief Deliveries so far, by connection: (sender, signal, receiver, slot).
    std::map<std::tuple<const QObject *, int, const QObject *, quintptr>, qint64> m_delivered;
    std::vector<SlotRow> m_rows; ///< In the order first delivered.
    /// @brief The (receiver id, callee key) of each signal's deliveries, and (receiver id, "").
    std::map<SignalKey, std::set<std::pair<QString, QString>>> m_seenSlots;
    std::map<std::tuple<QString, QString, QString>, std::size_t> m_rowIndex; ///< Into m_rows.
    std::vector<TraceRow> m_followedRows; ///< Followed signals, in the order first emitted.
    std::map<std::pair<QString, QString>, std::size_t> m_followedIndex; ///< Into it.
    std::vector<OrderLine> m_order; ///< The lowest-numbered records, sorted.
    qint64 m_deliveriesRecorded = 0; ///< Deliveries recorded as events.
    qint64 m_notRecorded = 0; ///< Only counted.
    qint64 m_followed = 0; ///< Followed records made.
    bool m_saidLimit = false; ///< A watch said it reached a limit.
};

/// @brief Why queued deliveries can't be recorded, or an empty string (design 0103, section 3).
QString metaCallLayoutProblem();
/// @brief @p signal's index among all the signals of its class, as Qt's callbacks give it.
int signalIndexOf(const QMetaMethod &signal);

/// @brief What a trace leaves behind: its summary, as text and as JSON.
struct TraceSummary
{
    QString text; ///< For people: the trace_end event's message.
    QJsonObject json; ///< The same, structured.
    QString message; ///< What json doesn't say: the tool result's `$message` (design 0040).
};

/// @brief The connections of a signal with deliveries not seen that no seen delivery
///        matches (design 0126): the ones that could have been them.
struct NamedUnseen
{
    QString objectId; ///< The sender's id.
    QString signature; ///< The signal's.
    qint64 unseen = 0; ///< Deliveries not seen.
    QList<Detail::ConnectionRow> rows; ///< At most kMaxUnseenNamed.
    qsizetype more = 0; ///< Those past it.
    QString why; ///< Why none could be read, or empty.
};

/// @brief Requests for the connections of @p unseen, one each, as @p requestFor makes them
///        for each sender (its sender null: not named).
QList<Detail::ConnectionRequest>
unseenRequests(const std::vector<UnseenSignal> &unseen,
               const std::function<Detail::ConnectionRequest(const QObject *)> &requestFor)
{
    QList<Detail::ConnectionRequest> requests;
    for (const UnseenSignal &u : unseen) {
        Detail::ConnectionRequest request = requestFor(u.signal.first);
        request.signalIndexes = { u.signal.second };
        requests.append(request);
    }
    return requests;
}

/// @brief Matches @p answers, one for each of @p unseen, against what @p log saw.
std::vector<NamedUnseen> matchUnseen(const SlotLog &log, const std::vector<UnseenSignal> &unseen,
                                     const QList<Detail::ConnectionAnswer> &answers)
{
    std::vector<NamedUnseen> named;
    for (std::size_t i = 0; i < unseen.size(); ++i) {
        const UnseenSignal &u = unseen.at(i);
        NamedUnseen n{ u.objectId, u.signature, u.unseen, { }, 0, { } };
        const Detail::ConnectionAnswer answer = answers.value(static_cast<qsizetype>(i));
        n.why = answer.why;
        for (const Detail::ConnectionRow &row : answer.rows.value(0)) {
            // Another thread's receiver is only an id: any delivery to it matches.
            const QString callee = row.otherThread ? QString() : calleeKey(row.slot, row.function);
            if (log.delivered(u.signal, row.receiver, callee))
                continue;
            if (n.rows.size() < kMaxUnseenNamed) {
                n.rows << row;
            } else {
                ++n.more;
            }
        }
        named.push_back(std::move(n));
    }
    return named;
}

/// @brief The note naming @p named, after a heading; empty if none has a row or a reason.
///        @p describe gives a sender's description from its id.
QStringList unseenLines(const std::vector<NamedUnseen> &named,
                        const std::function<QString(const QString &)> &describe)
{
    QStringList lines;
    for (const NamedUnseen &n : named) {
        if (n.rows.isEmpty() && n.why.isEmpty())
            continue; // each connection had a delivery seen: QML's, or a tie (0103, section 8)
        const QString head = QStringLiteral("  %1 %2, %3 not seen")
                                     .arg(describe(n.objectId), n.signature)
                                     .arg(n.unseen);
        if (!n.why.isEmpty()) {
            lines << head + QStringLiteral(": not named, %1").arg(n.why);
            continue;
        }
        lines << head + QLatin1Char(':');
        for (const Detail::ConnectionRow &row : n.rows)
            lines << QStringLiteral("    ") + row.line();
        if (n.more > 0) {
            lines << QStringLiteral("    and %1 more; object_inspect with connections lists "
                                    "them all")
                             .arg(n.more);
        }
    }
    if (!lines.isEmpty())
        lines.prepend(QStringLiteral("Not seen, of the connections there at the end:"));
    return lines;
}

/// @brief @p n as data, for a signal's row: unseenConnections, and unseenMore or unseenWhy.
void insertUnseen(QJsonObject *row, const NamedUnseen &n)
{
    QJsonArray rows;
    for (const Detail::ConnectionRow &r : n.rows)
        rows.append(r.toJson());
    row->insert(QStringLiteral("unseenConnections"), rows);
    if (n.more > 0)
        row->insert(QStringLiteral("unseenMore"), n.more);
    if (!n.why.isEmpty())
        row->insert(QStringLiteral("unseenWhy"), n.why);
}

/// @brief How a trace is set up: the signal_trace_start arguments.
struct TraceOptions
{
    int id = 0; ///< Trace id.
    QPointer<QObject> root; ///< The subtree's root; null for every root.
    int maxDepth = -1; ///< How far below the root; -1 for no limit.
    QRegularExpression include; ///< Signal names to trace (empty pattern: all).
    QRegularExpression exclude; ///< Signal names to leave out (empty pattern: none).
    int durationMs = kDefaultDurationMs; ///< When it ends by itself.
    bool recordSlots = false; ///< Also record the slots each signal ran (design 0103).
    std::shared_ptr<SignalSink> sink; ///< Where slot records go, from any thread.
    /// @brief How long the end waits for another thread's connections (design 0126).
    std::chrono::milliseconds namesLimit{ 0 };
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
        if (m_options.recordSlots && !m_spied) {
            m_slotsWhy = m_heardWhy;
        } else if (m_options.recordSlots) {
            // Before any target is added: the callbacks find the log through the counter.
            m_slots = std::make_shared<SlotLog>(m_options.id, false, m_options.sink,
                                                m_counter.get(), metaCallLayoutProblem());
            m_counter->slotLog = m_slots;
            SpyRegistry::get().addSlotUser();
        }
        // The clocks start before any object is connected: from then on, other threads read
        // them (the 1.17.0 review: restarting them after was a data race).
        m_clock.start();
        if (m_slots)
            m_slots->start();
        if (QObject *root = m_options.root.data()) {
            connectSubtree(root, 0);
            connect(root, &QObject::destroyed, this,
                    [this] { end(QStringLiteral("its root was destroyed")); });
        } else {
            for (QObject *top : roots())
                connectSubtree(top, 0);
        }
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
    /// @brief The slot records, with `slots` (design 0103); nullptr without, or when the
    ///        callbacks aren't Sonde's.
    const SlotLog *slotLog() const { return m_slots.get(); }
    /// @brief Why slots aren't recorded, though asked for.
    const QString &slotsWhy() const { return m_slotsWhy; }

    /// @brief Records one emission of @p signal of @p handler's object: emission @p number
    ///        (0: the next one), inside emission @p in (0 for none). Main thread only.
    void record(TraceHandler *handler, const QMetaMethod &signal, const QVariantList &args,
                qint64 number = 0, qint64 in = 0, const EmissionExtra &extra = { })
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

        if (m_counter->recorded.load() >= kMaxRecorded || row.recorded >= kMaxRecordedPerSignal) {
            ++m_notRecorded;
            return;
        }
        ++m_counter->recorded;
        ++m_emissionsRecorded;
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
        if (extra.at >= 0) {
            data.insert(QStringLiteral("thread"), extra.thread);
            data.insert(QStringLiteral("at"), extra.at);
        }
        m_events->emitEvent(LogLevel::Info, text, QStringLiteral("trace"), data);
        if (m_spied || m_stoppedSpying)
            addOrderLine({ number, in, text, extra.thread, extra.at, -1 });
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
        if (m_slots)
            m_slots->forget(object);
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
        // The signals with deliveries not seen, and their senders, while the handlers have
        // them (design 0126). A followed signal's sender has no handler: not named.
        std::vector<UnseenSignal> unseen;
        if (m_slots)
            unseen = m_slots->unseenSignals();
        const QList<Detail::ConnectionRequest> requests =
                unseenRequests(unseen, [this](const QObject *sender) {
                    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast): a key only
                    const auto it = m_handlers.constFind(const_cast<QObject *>(sender));
                    return it != m_handlers.cend() ? (*it)->connectionRequest()
                                                   : Detail::ConnectionRequest{ };
                });
        for (TraceHandler *handler : std::as_const(m_handlers))
            handler->retire();
        m_handlers.clear();
        Detail::readConnections(requests, this, m_options.namesLimit,
                                [this, reason, unseen](const QList<Detail::ConnectionAnswer> &a) {
                                    if (m_slots)
                                        m_named = matchUnseen(*m_slots, unseen, a);
                                    finishEnd(reason);
                                });
    }

    /// @brief Makes the summary, tells the events and the trace's owner, and goes.
    void finishEnd(const QString &reason)
    {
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
        if (m_slots)
            SpyRegistry::get().removeSlotUser();
        SpyRegistry::get().release();
    }

    /// @brief Keeps @p line if it is among the kMaxOrderLines lowest numbers: a worker's
    ///        emission is recorded later, so numbers may come out of order.
    void addOrderLine(OrderLine line)
    {
        const auto at = std::lower_bound(
                m_order.begin(), m_order.end(), line.number,
                [](const OrderLine &l, qint64 number) { return l.number < number; });
        if (at == m_order.end() && m_order.size() >= static_cast<std::size_t>(kMaxOrderLines))
            return;
        m_order.insert(at, std::move(line));
        if (m_order.size() > static_cast<std::size_t>(kMaxOrderLines))
            m_order.pop_back();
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
            SpyRegistry::get().add(object,
                                   { m_counter,
                                     handler,
                                     handler->slotsBySignalIndex(),
                                     SpyTarget::Kind::Traced,
                                     { },
                                     { } });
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

    /// @brief The order lines as text: in the order they began, each under the one it
    ///        happened inside (design 0086); with `slots`, a tree by cause (design 0103).
    QStringList orderText(qint64 recorded) const
    {
        std::vector<OrderLine> order = m_order;
        if (m_slots) {
            const std::vector<OrderLine> more = m_slots->orderLines();
            order.insert(order.end(), more.begin(), more.end());
        }
        std::sort(order.begin(), order.end(),
                  [](const OrderLine &a, const OrderLine &b) { return a.number < b.number; });
        if (order.size() > static_cast<std::size_t>(kMaxOrderLines))
            order.resize(kMaxOrderLines);
        QStringList notes;
        const QString first = recorded > kMaxOrderLines
                ? QStringLiteral(" (the first %1)").arg(kMaxOrderLines)
                : QString();
        if (!m_slots) {
            notes << QStringLiteral("In the order they began%1:").arg(first);
            QHash<qint64, int> depths;
            for (const OrderLine &line : order) {
                const int depth = line.parent > 0 ? depths.value(line.parent, 0) + 1 : 0;
                depths.insert(line.number, depth);
                notes << QStringLiteral("%1#%2 %3")
                                 .arg(QString(qsizetype{ 2 } * (depth + 1), QLatin1Char(' ')))
                                 .arg(line.number)
                                 .arg(line.text);
            }
            return notes;
        }
        // A tree by cause (design 0103, decision 7): each record under its parent, siblings
        // in the order of their numbers; one whose parent isn't listed at the top.
        notes << QStringLiteral("By cause, each under what caused it%1:").arg(first);
        QSet<qint64> listed;
        for (const OrderLine &line : order)
            listed.insert(line.number);
        std::map<qint64, std::vector<const OrderLine *>> children;
        std::vector<const OrderLine *> top;
        for (const OrderLine &line : order) {
            if (line.parent > 0 && listed.contains(line.parent)) {
                children[line.parent].push_back(&line);
            } else {
                top.push_back(&line);
            }
        }
        const std::function<void(const OrderLine *, int)> print = [&](const OrderLine *line,
                                                                      int depth) {
            const QString head =
                    QStringLiteral("%1#%2 %3")
                            .arg(QString(qsizetype{ 2 } * (depth + 1), QLatin1Char(' ')))
                            .arg(line->number)
                            .arg(line->text);
            QString tail = QStringLiteral("  %1 %2").arg(line->thread, -8).arg(line->at, 8, 'f', 3);
            if (line->ms >= 0)
                tail += QStringLiteral("  %1 ms").arg(line->ms, 0, 'f', 2);
            notes << head.leftJustified(60) + tail;
            const auto kids = children.find(line->number);
            if (kids == children.end())
                return;
            for (const OrderLine *kid : kids->second)
                print(kid, depth + 1);
        };
        for (const OrderLine *line : top)
            print(line, 0);
        return notes;
    }

    /// @brief How a signal's connections went (design 0103, section 8), as text: "3
    ///        connected: 1 direct, 1 queued, 1 not seen".
    static QString connectedText(const SignalSlots &s, qint64 emissions)
    {
        if (s.connected < 0)
            return { };
        QStringList parts;
        for (const QString &type : { QStringLiteral("direct"), QStringLiteral("queued"),
                                     QStringLiteral("blocking"), QStringLiteral("qml") }) {
            if (const qint64 n = s.seen.value(type); n > 0)
                parts << QStringLiteral("%1 %2").arg(n).arg(type);
        }
        parts << QStringLiteral("%1%2 not seen")
                         .arg(s.atMost ? QStringLiteral("at most ") : QString())
                         .arg(s.unseen());
        return QStringLiteral("; %1 connected: %2%3")
                .arg(s.connected)
                .arg(emissions > 1 ? QStringLiteral("over %1 emissions, ").arg(emissions)
                                   : QString())
                .arg(parts.join(QStringLiteral(", ")));
    }

    /// @brief One signal's row of the summary, with its line appended to @p lines.
    ///        @p count is what slots counted of it, if they did; @p followed, whether it
    ///        was reached across a queued hop.
    static QJsonObject rowSummary(const TraceRow &row, const SignalSlots *count, bool followed,
                                  QStringList *lines)
    {
        const QString numbers = row.count == 1
                ? QStringLiteral("#%1").arg(row.first)
                : QStringLiteral("#%1..#%2").arg(row.first).arg(row.last);
        *lines << QStringLiteral("  %1x %2 %3 (%4%5)%6%7")
                          .arg(row.count)
                          .arg(row.object, row.signature, numbers,
                               row.capped() ? QStringLiteral(", %1 recorded").arg(row.recorded)
                                            : QString(),
                               followed ? QStringLiteral(", followed") : QString(),
                               count ? connectedText(*count, row.count) : QString());
        QJsonObject json{ { QStringLiteral("object"), row.objectId },
                          { QStringLiteral("description"), row.object },
                          { QStringLiteral("signal"), row.signature },
                          { QStringLiteral("count"), row.count },
                          { QStringLiteral("first"), row.first },
                          { QStringLiteral("last"), row.last },
                          { QStringLiteral("recorded"), row.recorded },
                          { QStringLiteral("capped"), row.capped() } };
        if (followed)
            json.insert(QStringLiteral("followed"), true);
        if (count && count->connected >= 0) {
            json.insert(QStringLiteral("connected"), count->connected);
            json.insert(QStringLiteral("unseen"), count->unseen());
            if (count->atMost)
                json.insert(QStringLiteral("atMost"), true);
        }
        return json;
    }

    /// @brief Adds to @p json, @p row's, what could have been its deliveries not seen.
    void addUnseen(QJsonObject *json, const TraceRow &row) const
    {
        for (const NamedUnseen &n : m_named) {
            if (n.objectId == row.objectId && n.signature == row.signature)
                insertUnseen(json, n);
        }
    }
    /// @brief The note naming what wasn't seen, its senders described as in @p rows.
    QStringList unseenNote(const std::vector<TraceRow> &rows) const
    {
        QHash<QString, QString> described;
        for (const TraceRow &row : rows)
            described.insert(row.objectId, row.object);
        return unseenLines(m_named,
                           [&described](const QString &id) { return described.value(id, id); });
    }

    /// @brief The summary, for the event and for signal_trace_stop.
    TraceSummary makeSummary(const QString &reason) const
    {
        std::vector<TraceRow> rows = m_rows;
        QHash<std::pair<QString, QString>, SignalSlots> counts;
        if (m_slots) {
            const std::vector<TraceRow> followed = m_slots->followedRows();
            rows.insert(rows.end(), followed.begin(), followed.end());
            counts = m_slots->signalCounts();
        }
        const auto ownRows = m_rows.size();
        QSet<QString> objects;
        for (const TraceRow &row : rows)
            objects.insert(row.objectId);
        QStringList lines;
        QStringList notes; // the lines that aren't one signal's row
        const qint64 deliveries = m_counter->deliveries.load();
        const qint64 emissions = m_counter->emissions.load() - deliveries;
        const qint64 recorded = m_emissionsRecorded;
        const qint64 deliveriesRecorded = m_slots ? m_slots->deliveriesRecorded() : 0;
        lines << QStringLiteral("Trace %1 ended (%2), after %3 ms: %4 emission(s) of %5 "
                                "signal(s) from %6 object(s); %7 recorded as events from '%8'.")
                         .arg(m_options.id)
                         .arg(reason)
                         .arg(m_clock.isValid() ? m_clock.elapsed() : 0)
                         .arg(emissions)
                         .arg(rows.size())
                         .arg(objects.size())
                         .arg(recorded)
                         .arg(kSourceName);
        QJsonArray rowsJson;
        const auto shown = std::min<std::size_t>(rows.size(), kMaxSummaryRows);
        for (std::size_t i = 0; i < shown; ++i) {
            const TraceRow &row = rows.at(i);
            const auto count = counts.constFind({ row.objectId, row.signature });
            QJsonObject json = rowSummary(row, count != counts.cend() ? &*count : nullptr,
                                          i >= ownRows, &lines);
            addUnseen(&json, row);
            rowsJson.append(json);
        }
        notes << lines.constFirst();
        QJsonArray slotRows;
        if (m_slots) {
            QStringList slotLines;
            slotRows = m_slots->slotRows(&slotLines);
            if (!slotLines.isEmpty()) {
                lines << QStringLiteral("Slots run: %1 deliveries, %2 recorded as events:")
                                 .arg(deliveries)
                                 .arg(deliveriesRecorded);
                lines << slotLines;
            }
            notes << QString(kDirectFunctorGap);
        }
        const bool began = m_spied || m_stoppedSpying;
        if (began && !m_order.empty()) {
            notes << orderText(recorded);
        } else if (!began && emissions > 1) {
            notes << QStringLiteral("In the order the trace heard them (%1): a signal emitted "
                                    "inside a slot is listed before the signal that called it.")
                             .arg(m_heardWhy);
        }
        if (rows.size() > shown) {
            notes << QStringLiteral("  ... and %1 more signal(s); read the events for them")
                             .arg(rows.size() - shown);
        }
        if (!m_destroyed.isEmpty()) {
            notes << QStringLiteral("Destroyed during the trace: %1")
                             .arg(m_destroyed.join(QStringLiteral(", ")));
        }
        const qint64 notRecorded = m_notRecorded + (m_slots ? m_slots->notRecorded() : 0);
        if (notRecorded > 0) {
            notes << QStringLiteral("Counted above but not recorded as events (limit %1 per "
                                    "signal%2, %3 per trace%4): %5.")
                             .arg(kMaxRecordedPerSignal)
                             .arg(m_slots ? QStringLiteral(" or slot") : QString())
                             .arg(kMaxRecorded)
                             .arg(m_slots ? QStringLiteral(", %1 followed").arg(kMaxFollowed)
                                          : QString())
                             .arg(notRecorded);
        }
        if (const QString capped = cappedNames(); !capped.isEmpty()) {
            notes << QStringLiteral("Reached the limit of %1 per signal: %2; 'exclude' leaves "
                                    "such a signal out.")
                             .arg(kMaxRecordedPerSignal)
                             .arg(capped);
        }
        if (emissions == 0)
            notes << QStringLiteral("Nothing was emitted.");
        notes << unseenNote(rows);
        lines << notes.mid(1);
        QJsonObject json{
            { QStringLiteral("trace"), m_options.id },
            { QStringLiteral("reason"), reason },
            { QStringLiteral("emissions"), emissions },
            { QStringLiteral("order"), began ? QStringLiteral("began") : QStringLiteral("heard") },
            { QStringLiteral("recorded"), recorded },
            { QStringLiteral("notRecorded"), notRecorded },
            { QStringLiteral("signals"), rowsJson },
            { QStringLiteral("destroyed"), QJsonArray::fromStringList(m_destroyed) }
        };
        if (m_slots) {
            json.insert(QStringLiteral("slots"), slotRows);
            json.insert(QStringLiteral("deliveries"), deliveries);
            json.insert(QStringLiteral("deliveriesRecorded"), deliveriesRecorded);
        }
        return { lines.join(QLatin1Char('\n')), json, notes.join(QLatin1Char('\n')) };
    }

    TraceOptions m_options; ///< What to trace.
    std::vector<NamedUnseen> m_named; ///< What could have been its deliveries not seen (0126).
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
    std::shared_ptr<SlotLog> m_slots; ///< With `slots`: what the slots ran (design 0103).
    QString m_slotsWhy; ///< Why slots aren't recorded, though asked for.
    std::vector<OrderLine> m_order; ///< The lowest-numbered recorded emissions, sorted.
    qint64 m_emissionsRecorded = 0; ///< Emissions recorded as events.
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
      m_id(idFor(sender)),
      m_senderKey(sender)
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
            m_ownIndexes << signalIndexOf(m_signals.at(i));
            SlotRecording::ownConnection(sender, m_ownIndexes.constLast(), 1);
            SlotRecording::ownReceiver(this, 1);
        }
    }
    m_senderThread = sender->thread();
    Detail::installSondesEventFilter(sender, this);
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
                          qint64 in, const EmissionExtra &extra)
{
    if (m_trace)
        m_trace->record(this, signal, args, number, in, extra);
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

/// @brief What a frame of this thread's stack is.
enum class FrameKind : quint8 {
    Emission, ///< A signal's emission, traced or not.
    Slot, ///< A direct slot (design 0103).
    Delivery, ///< A queued delivery, or QML's handlers (design 0103).
};

/// @brief One trace's (or watch's) number for a frame.
struct FrameEntry
{
    std::shared_ptr<TraceCounter> counter; ///< Whose number.
    qint64 number = 0; ///< The number.
    int hops = 0; ///< Queued hops crossed from the traced emission (design 0103).
    std::shared_ptr<DeliveryStart> delivery; ///< A slot or delivery: what to record as it ends.
};

/// @brief An emission, slot or delivery under way on this thread.
struct SpyFrame
{
    FrameKind kind = FrameKind::Emission; ///< What it is.
    QObject *object = nullptr; ///< The sender, or the receiver of a slot.
    int index = -1; ///< The signal's index, or the slot's method index.
    quint64 epoch = 0; ///< SpyRegistry::epoch when it began.
    /// @brief Its number in each trace that recorded it.
    QVarLengthArray<FrameEntry, 2> numbers;
    /// @brief How many event loops ran on this thread when it began, while slots are
    ///        recorded; otherwise 0. A nested loop run inside it runs more.
    int loopLevel = 0;
    /// @brief An emission's connections that are Sonde's own, as it began.
    int own = 0;
    /// @brief Whether an emission's connections were counted (design 0107).
    bool counted = false;
};

/// @brief How many event loops run on this thread now.
int currentLoopLevel()
{
    const QThread *thread = QThread::currentThread();
    return thread ? thread->loopLevel() : 0;
}

/// @brief This thread's emissions under way, innermost last: the traced ones, and while a
///        trace records slots, every one, with slots and deliveries (design 0103).
///
/// A thread's thread_local objects are destroyed before Qt lets go of its data, which, for a
/// thread Qt adopted (a std::thread), emits signals of its own: during a trace with slots,
/// the callbacks then come here after the stack is gone (glibc caught it as a corrupt heap).
/// So the stack says when it has gone, and the thread's last emissions get a stack that is
/// never freed: a few hundred bytes for a thread that ends during such a trace.
std::vector<SpyFrame> &spyStack()
{
    thread_local bool gone = false; // trivially destructible: still readable after
    struct Holder
    {
        Holder() = default;
        Q_DISABLE_COPY_MOVE(Holder)
        ~Holder() { gone = true; }
        std::vector<SpyFrame> stack; ///< The stack.
    };
    if (gone) {
        thread_local std::vector<SpyFrame> *last = nullptr; // a plain pointer: never destroyed
        if (!last)
            last = new std::vector<SpyFrame>; // NOLINT(cppcoreguidelines-owning-memory): kept
        return *last;
    }
    thread_local Holder holder;
    return holder.stack;
}

/// @brief The innermost entry of @p trace in @p stack below @p below, in @p epoch; nullptr
///        if none.
const FrameEntry *enclosingEntry(const std::vector<SpyFrame> &stack, std::size_t below,
                                 const TraceCounter *trace, quint64 epoch)
{
    for (std::size_t i = below; i-- > 0;) {
        const SpyFrame &frame = stack.at(i);
        if (frame.epoch != epoch)
            break;
        for (const FrameEntry &entry : frame.numbers) {
            if (entry.counter.get() == trace)
                return &entry;
        }
    }
    return nullptr;
}

/// @brief The number, in @p trace, of the innermost record of @p stack below @p below
///        that @p trace recorded in @p epoch; 0 if none.
qint64 enclosingEmission(const std::vector<SpyFrame> &stack, std::size_t below,
                         const TraceCounter *trace, quint64 epoch)
{
    const FrameEntry *entry = enclosingEntry(stack, below, trace, epoch);
    return entry ? entry->number : 0;
}

/// @brief Pops @p frame (begun at @p at) off @p stack, with anything left above it.
void popTo(std::vector<SpyFrame> &stack, std::size_t at)
{
    if (stack.size() > at)
        stack.resize(at);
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
    if (!stack.empty() && stack.back().kind == FrameKind::Emission
        && stack.back().object == was.sender && stack.back().index == was.signalIndex) {
        stack.pop_back();
    }
    return false;
}

/// @brief The signal of @p mo with index @p signalIndex, as Qt's callbacks count them;
///        invalid if there is none.
QMetaMethod signalOf(const QMetaObject *mo, int signalIndex)
{
    std::vector<const QMetaObject *> chain;
    for (const QMetaObject *m = mo; m; m = m->superClass())
        chain.push_back(m);
    int index = signalIndex;
    for (auto it = chain.rbegin(); it != chain.rend(); ++it) {
        const int own = ownSignalCount(*it);
        if (index < own)
            return (*it)->method((*it)->methodOffset() + index);
        index -= own;
    }
    return { };
}

/// @brief Gives protected QObject::receivers() a pointer to member, without a cast of the
///        object: public API, though protected (design 0103, section 8).
struct ReceiversAccess : QObject
{
    using QObject::receivers;
};

/// @brief How many connections @p signal of @p sender has, QML's handlers included.
int receiversOf(const QObject *sender, const QMetaMethod &signal)
{
    int (QObject::*const count)(const char *) const = &ReceiversAccess::receivers;
    const QByteArray name = QByteArray::number(QSIGNAL_CODE) + signal.methodSignature();
    return (sender->*count)(name.constData());
}

/// @brief Whether @p receiver's method @p methodIndex is one of Sonde's own: a trace's
///        handler, or a watch's watcher, whose slot is past its class's methods.
bool isSondes(const QObject *receiver, int methodIndex)
{
    const QMetaObject *mo = receiver->metaObject();
    return methodIndex >= mo->methodCount()
            || std::strcmp(mo->className(), "SondeSignalTrace") == 0;
}

/// @brief Whether frame entry @p entry is a trace's or watch's own signal, whose
///        connections are counted: it records slots, and wasn't reached across a hop.
bool countsConnections(const FrameEntry &entry)
{
    return entry.counter->slotLog && entry.hops == 0 && !entry.counter->ended.load();
}

/// @brief Counts the connections of emission @p frame, once, for the traces and watches that
///        record its slots (design 0107). Called from the slot callback of Sonde's own
///        connection to the signal: there Qt holds the reference to the sender's connections
///        that stops another thread freeing them, which it doesn't yet in the begin callback.
void countConnections(SpyFrame &frame)
{
    frame.counted = true;
    if (std::none_of(frame.numbers.begin(), frame.numbers.end(), countsConnections))
        return;
    const QMetaMethod signal = signalOf(frame.object->metaObject(), frame.index);
    if (!signal.isValid())
        return;
    const int connected = std::max(0, receiversOf(frame.object, signal) - frame.own);
    for (const FrameEntry &entry : frame.numbers) {
        if (countsConnections(entry))
            entry.counter->slotLog->noteConnected({ frame.object, frame.index }, connected);
    }
}

/// @brief One trace that follows an emission.
struct Hit
{
    std::shared_ptr<TraceCounter> trace; ///< Its counter.
    QPointer<TraceHandler> handler; ///< Traced: the handler that records it.
    QMetaMethod signal; ///< The signal.
    QThread *thread = nullptr; ///< The handler's thread.
    SpyTarget::Kind kind = SpyTarget::Kind::Traced; ///< Why it follows it.
};

/// @brief Adds the traces that follow this emission across a queued hop (design 0103,
///        section 5): those whose innermost record on this thread is inside a queued delivery
///        within kMaxHops, and that don't follow it already.
void followAcross(const std::vector<SpyFrame> &stack, std::size_t at, quint64 epoch,
                  QObject *sender, int signalIndex, QVarLengthArray<Hit, 2> &hits)
{
    QVarLengthArray<const TraceCounter *, 2> looked;
    const int level = stack.at(at).loopLevel;
    for (std::size_t i = at; i-- > 0;) {
        const SpyFrame &frame = stack.at(i);
        // What a nested event loop runs, inside a slot, isn't caused by that slot.
        if (frame.epoch != epoch || frame.loopLevel < level)
            break;
        for (const FrameEntry &entry : frame.numbers) {
            const TraceCounter *counter = entry.counter.get();
            if (looked.contains(counter))
                continue;
            looked.append(counter);
            if (!counter->slotLog || counter->ended.load() || entry.hops < 1
                || entry.hops > kMaxHops)
                continue;
            if (std::any_of(hits.begin(), hits.end(),
                            [counter](const Hit &h) { return h.trace.get() == counter; })) {
                continue;
            }
            const QMetaMethod signal = signalOf(sender->metaObject(), signalIndex);
            if (!signal.isValid() || !counter->slotLog->takeFollowed())
                continue;
            // So its queued deliveries are tied by order too.
            SpyRegistry::get().addFollowed(sender, entry.counter, signalIndex, signal);
            hits.append({ entry.counter, nullptr, signal, nullptr, SpyTarget::Kind::Followed });
        }
    }
}

/// @brief Records the beginning of an emission in the traces that follow it.
/// @return Whether it pushed a frame on this thread's stack.
// Qt's argv: it can't be const.
// NOLINTNEXTLINE(misc-const-correctness, readability-function-cognitive-complexity)
bool beginEmission(QObject *sender, int signalIndex, void **argv)
{
    SpyRegistry &registry = SpyRegistry::get();
    const bool slotsOn = slotRecorders().load(std::memory_order_relaxed) > 0;
    QVarLengthArray<Hit, 2> hits;
    bool untraced = false; // the sender is watched or followed
    int own = 0;
    const quint64 epoch = registry.epoch.load(std::memory_order_acquire);
    {
        const std::shared_lock lock(registry.lock);
        const auto it = registry.targets.constFind(sender);
        if (it == registry.targets.cend() && !slotsOn)
            return false;
        if (it != registry.targets.cend()) {
            for (const SpyTarget &target : *it) {
                if (target.kind != SpyTarget::Kind::Traced)
                    untraced = true;
                const auto slot = target.slotOf.constFind(signalIndex);
                if (slot == target.slotOf.cend() || target.trace->ended.load())
                    continue;
                // A traced handler is alive while it is in the registry: a QPointer made now
                // is safe, and tells later whether it still is.
                if (target.kind == SpyTarget::Kind::Traced) {
                    hits.append({ target.trace, target.handler, target.handler->signalAt(*slot),
                                  target.handler->thread(), target.kind });
                } else {
                    hits.append({ target.trace, nullptr, target.methods.value(*slot), nullptr,
                                  target.kind });
                }
            }
        }
        if (slotsOn)
            own = registry.own.value({ sender, signalIndex }, 0);
    }
    // destroyed() is signal 0: Sonde holds no connection that would drop these.
    if (untraced && signalIndex == 0) {
        registry.dropUntraced(sender);
        hits.removeIf([](const Hit &h) { return h.kind != SpyTarget::Kind::Traced; });
    }
    if (hits.isEmpty() && !slotsOn)
        return false;
    std::vector<SpyFrame> &stack = spyStack();
    while (!stack.empty() && stack.back().epoch != epoch)
        stack.pop_back(); // left by an earlier installation, removed mid-emission
    const std::size_t at = stack.size();
    stack.push_back({ FrameKind::Emission,
                      sender,
                      signalIndex,
                      epoch,
                      { },
                      slotsOn ? currentLoopLevel() : 0 });
    const SignalCapture::Guard guard;
    if (!guard.active())
        return true; // emitted by Sonde's own recording
    if (slotsOn && signalIndex != 0)
        followAcross(stack, at, epoch, sender, signalIndex, hits);
    const bool anySlots =
            std::any_of(hits.begin(), hits.end(), [](const Hit &h) { return h.trace->slotLog; });
    if (!anySlots && hits.isEmpty())
        return true;
    QString objectId;
    QString thread;
    if (anySlots) {
        // Counted later, by countConnections(): here Qt doesn't yet hold the reference that
        // keeps the sender's connections alive (design 0107).
        stack.at(at).own = own;
        objectId = idFor(sender);
        thread = currentThreadName();
    }
    for (const Hit &hit : hits) {
        const FrameEntry *outer = enclosingEntry(stack, at, hit.trace.get(), epoch);
        const qint64 in = outer ? outer->number : 0;
        int hops = 0;
        bool record = true;
        if (hit.kind == SpyTarget::Kind::Followed) {
            // Recorded only inside the chain of queued deliveries that reached it.
            hops = outer ? outer->hops : 0;
            record = hops >= 1 && hops <= kMaxHops;
        }
        const qint64 number = record ? ++hit.trace->emissions : 0;
        SlotLog *log = hit.trace->slotLog.get();
        if (log) {
            log->noteEmission({ sender, signalIndex }, objectId,
                              QString::fromLatin1(hit.signal.methodSignature()), number, hops);
        }
        if (!record)
            continue;
        stack.at(at).numbers.append({ hit.trace, number, hops, nullptr });
        if (hit.kind == SpyTarget::Kind::Watched)
            continue; // its watcher records the emission, and asks for its number
        const QVariantList args = SignalCapture::arguments(hit.signal, argv);
        if (hit.kind == SpyTarget::Kind::Followed) {
            log->recordFollowedEmission(sender, hit.signal, args, number, in);
            continue;
        }
        EmissionExtra extra;
        if (log) {
            extra = { toMs(log->nowNs()), thread };
        }
        if (QThread::currentThread() == hit.thread) {
            if (hit.handler)
                hit.handler->record(hit.signal, args, number, in, extra);
            continue;
        }
        // A worker emitted a main-thread object's signal: record it on the main thread.
        if (QCoreApplication *app = QCoreApplication::instance()) {
            QMetaObject::invokeMethod(
                    app,
                    [handler = hit.handler, signal = hit.signal, args, number, in, extra] {
                        if (handler)
                            handler->record(signal, args, number, in, extra);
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

/// @brief Qt's end callback: after the last slot of every emission in the process. Pops the
///        emission's frame, and any slot left above it by a set swapped mid-slot.
// Qt's EndCallback: its parameter can't be const.
// NOLINTNEXTLINE(misc-const-correctness)
void signalEnd(QObject *sender, int signalIndex)
{
    takePending(nullptr, -1); // an abandoned one: see takePending()
    std::vector<SpyFrame> &stack = spyStack();
    for (std::size_t i = stack.size(); i-- > 0;) {
        const SpyFrame &frame = stack.at(i);
        if (frame.kind == FrameKind::Emission && frame.object == sender
            && frame.index == signalIndex) {
            if (!frame.counted) {
                for (const FrameEntry &entry : frame.numbers) {
                    if (countsConnections(entry))
                        entry.counter->slotLog->noteUncounted({ sender, signalIndex });
                }
            }
            popTo(stack, i);
            return;
        }
        if (frame.kind != FrameKind::Slot)
            return;
    }
}

/// @brief The start of a delivery to @p receiver, for the frame entry of @p counter: its
///        number taken.
std::shared_ptr<DeliveryStart> startDelivery(TraceCounter &counter, const DeliveryStart &common,
                                             qint64 from, qint64 in, int hops)
{
    auto d = std::make_shared<DeliveryStart>(common);
    d->number = ++counter.emissions;
    ++counter.deliveries;
    d->from = from;
    d->in = in;
    d->hops = hops;
    d->startNs = counter.slotLog->nowNs();
    return d;
}

/// @brief Records the deliveries of @p frame, which just ended.
void endDeliveries(const SpyFrame &frame)
{
    for (const FrameEntry &entry : frame.numbers) {
        if (entry.delivery && entry.counter->slotLog) {
            entry.counter->slotLog->recordDelivery(*entry.delivery,
                                                   entry.counter->slotLog->nowNs());
        }
    }
}

/// @brief Qt's slot begin callback, in Sonde's set while a trace records slots: before a
///        direct slot connected by method (design 0103, section 2). Ties it to the emission on
///        top of this thread's stack.
// Qt's BeginCallback: its parameters can't be const.
// NOLINTNEXTLINE(misc-const-correctness)
void slotBegin(QObject *receiver, int methodIndex, void ** /*argv*/)
{
    if (slotRecorders().load(std::memory_order_relaxed) == 0)
        return;
    std::vector<SpyFrame> &stack = spyStack();
    SpyFrame frame{ FrameKind::Slot,
                    receiver,
                    methodIndex,
                    SpyRegistry::get().epoch.load(std::memory_order_acquire),
                    { },
                    currentLoopLevel() };
    SpyFrame *top = stack.empty() ? nullptr : &stack.back();
    const SignalCapture::Guard guard;
    const bool inEmission = top && top->kind == FrameKind::Emission && top->epoch == frame.epoch
            && !top->numbers.isEmpty();
    const bool sondes = isSondes(receiver, methodIndex);
    if (guard.active() && inEmission && sondes && !top->counted)
        countConnections(*top);
    if (guard.active() && inEmission && !sondes) {
        DeliveryStart common;
        for (const FrameEntry &entry : top->numbers) {
            if (!entry.counter->slotLog || entry.counter->ended.load())
                continue;
            if (common.connection.isEmpty()) {
                common.signal = { top->object, top->index };
                common.objectId = idFor(receiver);
                common.description = describeAnywhere(receiver);
                common.slot = QString::fromLatin1(
                        receiver->metaObject()->method(methodIndex).methodSignature());
                common.connection = QStringLiteral("direct");
                common.thread = currentThreadName();
            }
            common.followed = entry.hops > 0;
            frame.numbers.append({ entry.counter, 0, entry.hops,
                                   startDelivery(*entry.counter, common, entry.number, entry.number,
                                                 entry.hops) });
            frame.numbers.back().number = frame.numbers.back().delivery->number;
        }
    }
    stack.push_back(std::move(frame));
}

/// @brief Qt's slot end callback: records the slot slotBegin() began, if it is on top.
// Qt's EndCallback: its parameter can't be const.
// NOLINTNEXTLINE(misc-const-correctness)
void slotEnd(QObject *receiver, int methodIndex)
{
    std::vector<SpyFrame> &stack = spyStack();
    if (stack.empty() || stack.back().kind != FrameKind::Slot || stack.back().object != receiver
        || stack.back().index != methodIndex) {
        return;
    }
    const SpyFrame frame = std::move(stack.back());
    stack.pop_back();
    endDeliveries(frame);
}

/// @brief Sonde's set: Qt keeps a pointer to it, so it never moves.
SignalSpyCallbacks *spyCallbacks()
{
    static SignalSpyCallbacks set{ &signalBegin, nullptr, &signalEnd, nullptr };
    return &set;
}

/// @brief Sonde's set while a trace or watch records slots (design 0103): with the slot
///        callbacks, which Qt calls for each direct slot connected by method.
SignalSpyCallbacks *spySlotCallbacks()
{
    static SignalSpyCallbacks set{ &signalBegin, &slotBegin, &signalEnd, &slotEnd };
    return &set;
}

/// @brief Whether @p set is one of Sonde's that record.
bool isSondesSet(const SignalSpyCallbacks *set)
{
    return set == spyCallbacks() || set == spySlotCallbacks();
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

// --- Queued deliveries: the event-notify callback (design 0103, section 3) ---------

/// @brief What the layout check expects of the calls it makes (design 0103, section 3).
struct LayoutProbe
{
    const QObject *sender = nullptr; ///< The sender of both calls.
    const QObject *receiver = nullptr; ///< The receiver of the method and the lambda.
    const QObject *memberReceiver = nullptr; ///< The receiver of &QObject::deleteLater.
    quintptr member = 0; ///< &QObject::deleteLater's first word (design 0113).
    int signalIndex = -1; ///< objectNameChanged()'s index.
    int method = -1; ///< deleteLater()'s method index.
    int seen = 0; ///< Calls the callback saw.
    int matched = 0; ///< Calls it read back as expected.
    bool memberMatched = false; ///< Whether the member-function pointer read back.
    const void *vtable = nullptr; ///< The first call's class's table; the others must share it.
};

/// @brief This thread's layout check, while it runs.
LayoutProbe *&layoutProbe()
{
    thread_local LayoutProbe *probe = nullptr;
    return probe;
}

/// @brief The event this thread is delivering itself, so the callback lets it through.
QEvent *&resending()
{
    thread_local QEvent *event = nullptr;
    return event;
}

/// @brief Whether the layout check passed: queued deliveries are recorded only then.
std::atomic<bool> &layoutChecked()
{
    static std::atomic<bool> checked{ false };
    return checked;
}

/// @brief The classes of QEvent::MetaCall events read as queued calls, by their tables
///        (vtableOf()): the one the layout check's calls had, and QMetaCallEvent's and
///        QQueuedMetaCallEvent's as looked up, if one of them is that one. Others, such as
///        QtDBus's calls, have another layout, and are let through unread. Set by the layout
///        check, before it is passed; nullptr where nothing is known.
std::array<std::atomic<const void *>, 3> &queuedCallVtables()
{
    static std::array<std::atomic<const void *>, 3> tables{ };
    return tables;
}

/// @brief Whether @p event, a QEvent::MetaCall event, is a queued call of a class the layout
///        check found, which readMetaCall() can read.
bool isQueuedCall(const QEvent *event)
{
    const void *const vtable = vtableOf(event);
    const auto &known = queuedCallVtables();
    return std::any_of(known.begin(), known.end(),
                       [vtable](const std::atomic<const void *> &table) {
                           const void *const value = table.load(std::memory_order_relaxed);
                           return value != nullptr && value == vtable;
                       });
}

/// @brief Whether the layout check read a slot object's member-function pointer back
///        (design 0113): until it has, a member-function slot is named by its class.
std::atomic<bool> &memberSlotsReadable()
{
    static std::atomic<bool> readable{ false };
    return readable;
}

/// @brief The layout check's part of the callback: reads back what it knows, and swallows
///        the call.
bool probeLayout(LayoutProbe &probe, const QObject *receiver, const QEvent *event, bool *result)
{
    const MetaCallFields call = readMetaCall(event);
    ++probe.seen;
    if (probe.vtable == nullptr)
        probe.vtable = vtableOf(event);
    bool ok = call.sender == probe.sender && call.signalId == probe.signalIndex
            && call.latch == nullptr && vtableOf(event) == probe.vtable;
    if (call.slotObj) {
        ok = ok && static_cast<const SlotObjectLayout *>(call.slotObj)->impl != nullptr;
        if (ok && receiver == probe.memberReceiver) {
            const MemberFunctionWords words = readMemberFunction(call.slotObj);
            probe.memberMatched = words.ptr == probe.member && !isVirtualMemberFunction(words);
        }
    } else {
        ok = ok && call.methodOffset + call.methodRelative == probe.method;
    }
    if (ok)
        ++probe.matched;
    *result = true; // never run: deleteLater() would delete the receiver
    return true;
}

/// @brief A slot object's function's demangled name @p n, shortened to what helps: the
///        functor's type, "lambda in X" or "a member function of X".
QString shortFunctionName(QString n)
{
    // QtPrivate::QCallableObject<Func, Args, R>::impl(...): the functor's type says more.
    for (const QLatin1StringView prefix : { QLatin1StringView("QtPrivate::QCallableObject<"),
                                            QLatin1StringView("QtPrivate::QFunctorSlotObject<"),
                                            QLatin1StringView("QtPrivate::QSlotObject<") }) {
        if (!n.startsWith(prefix))
            continue;
        int depth = 0;
        qsizetype end = prefix.size();
        for (; end < n.size(); ++end) {
            const QChar c = n.at(end);
            if (c == QLatin1Char('<') || c == QLatin1Char('(')) {
                ++depth;
            } else if ((c == QLatin1Char('>') || c == QLatin1Char(')')) && depth > 0) {
                --depth;
            } else if ((c == QLatin1Char(',') || c == QLatin1Char('>')) && depth == 0) {
                break;
            }
        }
        n = n.mid(prefix.size(), end - prefix.size()).trimmed();
        break;
    }
    static const QRegularExpression lambda(
            QStringLiteral("^(.*)::(\\$_\\d+|\\{lambda\\(.*\\)#\\d+\\}|'lambda.*')$"));
    // MSVC names the calling convention, "void (__cdecl Player::Stage::*)(…)", and each
    // names an anonymous namespace its own way.
    static const QRegularExpression member(
            QStringLiteral("\\((?:__\\w+\\s+)?((?:\\(anonymous namespace\\)|`anonymous "
                           "namespace'|[\\w:<>])+)::\\*\\)"));
    if (const QRegularExpressionMatch m = lambda.match(n); m.hasMatch()) {
        n = QStringLiteral("lambda in %1").arg(m.captured(1));
    } else if (const QRegularExpressionMatch m2 = member.match(n); m2.hasMatch()) {
        n = QStringLiteral("a member function of %1").arg(m2.captured(1));
    }
    return n;
}

/// @brief The name of a slot object's function, where it is certain, shortened to what
///        helps ("lambda in MainWindow::setup()"); else its module and offset (design 0103,
///        "Linux function names"), as a stack sample names a frame.
QJsonValue functionName(quintptr impl)
{
    static QMutex mutex;
    static QHash<quintptr, QJsonValue> known;
    {
        const QMutexLocker lock(&mutex);
        if (const auto it = known.constFind(impl); it != known.cend())
            return *it;
    }
    Detail::RawStack stack;
    stack.pcs.at(0) = impl;
    stack.count = 1;
    Detail::FrameNamer namer;
    const QJsonObject frame = namer.frames(stack).at(0).toObject();
    QJsonValue name;
    if (frame.contains(QStringLiteral("name"))) {
        name = shortFunctionName(frame.value(QStringLiteral("name")).toString());
    } else if (frame.contains(QStringLiteral("module"))) {
        const QJsonObject module =
                namer.modules().at(frame.value(QStringLiteral("module")).toInt()).toObject();
        name = QJsonObject{ { QStringLiteral("module"), module.value(QStringLiteral("name")) },
                            { QStringLiteral("offset"), frame.value(QStringLiteral("offset")) } };
    } else {
        name = QJsonObject{ { QStringLiteral("address"), frame.value(QStringLiteral("address")) } };
    }
    const QMutexLocker lock(&mutex);
    known.insert(impl, name);
    return name;
}

/// @brief The name of slot object @p slotObject's function, and for a member-function
///        pointer the member function's, where the layout check read one back (design 0113):
///        "Player::Stage::input(QVideoFrame const&)"; else "a member function of X", or "a
///        virtual member function of X".
QJsonValue slotFunctionNameWith(const void *slotObject, bool memberReadable)
{
    QJsonValue name = functionName(
            reinterpret_cast<quintptr>(static_cast<const SlotObjectLayout *>(slotObject)->impl));
    static const QString memberOf = QStringLiteral("a member function of ");
    if (!memberReadable || !name.isString() || !name.toString().startsWith(memberOf)) {
        return name;
    }
    const QString owner = name.toString().mid(memberOf.size());
    const QString virtualOne = QStringLiteral("a virtual member function of %1").arg(owner);
    const MemberFunctionWords words = readMemberFunction(slotObject);
    if (isVirtualMemberFunction(words))
        return virtualOne;
    QJsonValue member = functionName(words.ptr);
    if (!member.isString())
        return name; // no name: the class says more than a module and an offset
    // MSVC's pointer to a virtual function is a "vcall" thunk's address.
    if (member.toString().contains(QLatin1String("vcall")))
        return virtualOne;
    return member;
}

/// @brief slotFunctionNameWith(), with what the layout check of queued calls found.
QJsonValue slotFunctionName(const void *slotObject)
{
    return slotFunctionNameWith(slotObject, memberSlotsReadable().load(std::memory_order_relaxed));
}

/// @brief Delivers a queued call of a sender a trace or watch records slots of, itself,
///        between the frame and the record of the delivery (design 0103, section 3).
/// @return Whether it did; false lets Qt deliver it.
bool deliverRecorded(QObject *receiver, QEvent *event, bool *result)
{
    const MetaCallFields call = readMetaCall(event);
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast): only a key
    auto *sender = const_cast<QObject *>(call.sender);
    if (!sender || SignalCapture::recording())
        return false;
    const int signalIndex = call.signalId;
    SpyRegistry &registry = SpyRegistry::get();
    QVarLengthArray<std::pair<std::shared_ptr<TraceCounter>, SpyTarget::Kind>, 2> hits;
    {
        const std::shared_lock lock(registry.lock);
        const auto it = registry.targets.constFind(sender);
        if (it == registry.targets.cend())
            return false;
        for (const SpyTarget &target : *it) {
            if (target.trace->slotLog && target.trace->slotLog->queuedOn()
                && !target.trace->ended.load() && target.slotOf.contains(signalIndex)) {
                hits.append({ target.trace, target.kind });
            }
        }
    }
    if (hits.isEmpty())
        return false;
    const quint64 epoch = registry.epoch.load(std::memory_order_acquire);
    std::vector<SpyFrame> &stack = spyStack();
    const std::size_t at = stack.size();
    const quintptr slot = call.slotObj
            ? reinterpret_cast<quintptr>(call.slotObj)
            : static_cast<quintptr>(call.methodOffset + call.methodRelative);
    SpyFrame frame{ FrameKind::Delivery, receiver, -1, epoch, { }, currentLoopLevel() };
    DeliveryStart common;
    common.signal = { sender, signalIndex };
    common.objectId = idFor(receiver);
    common.description = describeAnywhere(receiver);
    if (call.slotObj) {
        common.function = slotFunctionName(call.slotObj);
    } else {
        common.slot = QString::fromLatin1(receiver->metaObject()
                                                  ->method(call.methodOffset + call.methodRelative)
                                                  .methodSignature());
    }
    common.connection = call.latch ? QStringLiteral("blocking") : QStringLiteral("queued");
    common.thread = currentThreadName();
    for (const auto &[counter, kind] : hits) {
        SlotLog *log = counter->slotLog.get();
        const Tie tie = log->tieQueued(common.signal, receiver, slot);
        // A delivery not tied, of a traced or watched object, is recorded as one hop.
        const bool tied = tie.from > 0;
        const int hops = (tied ? tie.hops : 0) + 1;
        const bool followed = kind == SpyTarget::Kind::Followed || (tied && tie.hops > 0);
        if ((tied && !tie.recorded) || (!tied && kind == SpyTarget::Kind::Followed)
            || hops > kMaxHops) {
            log->countOnly(); // outside the chain it follows, or past its hops
            continue;
        }
        DeliveryStart d = common;
        d.uncertain = tie.uncertain;
        d.note = tie.note;
        d.followed = followed;
        const qint64 in = enclosingEmission(stack, at, counter.get(), epoch);
        frame.numbers.append({ counter, 0, hops, startDelivery(*counter, d, tie.from, in, hops) });
        frame.numbers.back().number = frame.numbers.back().delivery->number;
    }
    if (frame.numbers.isEmpty())
        return false;
    stack.push_back(std::move(frame));
    QEvent *const outer = std::exchange(resending(), event);
    *result = QCoreApplication::sendEvent(receiver, event);
    resending() = outer;
    // The stack may have been left by an installation removed meanwhile: find the frame.
    if (stack.size() > at && stack.at(at).kind == FrameKind::Delivery
        && stack.at(at).object == receiver) {
        const SpyFrame done = std::move(stack.at(at));
        popTo(stack, at);
        endDeliveries(done);
    }
    return true;
}

/// @brief The event-notify callback (design 0103, section 3): registered once, never taken
///        away. With no trace recording slots, it returns after one load.
// QInternal's callback type: its argument can't be const.
bool eventNotify(void **data) // NOLINT(misc-const-correctness)
{
    if (LayoutProbe *probe = layoutProbe()) {
        const auto *event = static_cast<const QEvent *>(data[1]);
        const auto *target = static_cast<const QObject *>(data[0]);
        if (event->type() == QEvent::MetaCall
            && (target == probe->receiver || target == probe->memberReceiver)) {
            return probeLayout(*probe, target, event, static_cast<bool *>(data[2]));
        }
        return false;
    }
    if (slotRecorders().load(std::memory_order_relaxed) == 0)
        return false;
    auto *event = static_cast<QEvent *>(data[1]);
    if (event->type() != QEvent::MetaCall || resending() == event
        || !layoutChecked().load(std::memory_order_relaxed) || !isQueuedCall(event)) {
        return false;
    }
    return deliverRecorded(static_cast<QObject *>(data[0]), event, static_cast<bool *>(data[2]));
}

/// @brief Whether the event-notify callback is registered.
std::atomic<bool> &eventNotifyRegistered()
{
    static std::atomic<bool> registered{ false };
    return registered;
}

/// @brief Why queued deliveries can't be recorded, or an empty string: checks the copied
///        layout once, with a queued call of a method and of a functor between two of
///        Sonde's own objects, which the callback reads back and swallows. Main thread.
/// @brief A problem the tests make the layout check report, or empty.
QString &forcedLayoutProblem()
{
    static QString forced;
    return forced;
}

/// @brief Whether a test has said the member-function pointer can't be read (design 0113).
std::atomic<bool> &forcedMemberProblem()
{
    static std::atomic<bool> forced{ false };
    return forced;
}

/// @brief Whether the layout check, which runs once, read the member-function pointer back.
bool &memberLayoutRead()
{
    static bool read = false;
    return read;
}

QString metaCallLayoutProblem()
{
    if (!forcedLayoutProblem().isEmpty())
        return forcedLayoutProblem();
    static const QString problem = []() -> QString {
        if (!eventNotifyRegistered().load())
            return QStringLiteral("the event-notify callback isn't registered");
        QObject sender;
        QObject receiver;
        QObject memberReceiver;
        LayoutProbe probe;
        probe.sender = &sender;
        probe.receiver = &receiver;
        probe.memberReceiver = &memberReceiver;
        const auto member = &QObject::deleteLater;
        static_assert(sizeof(member) >= sizeof(probe.member));
        std::memcpy(&probe.member, &member, sizeof(probe.member));
        probe.signalIndex = signalIndexOf(QMetaMethod::fromSignal(&QObject::objectNameChanged));
        probe.method = QObject::staticMetaObject.indexOfSlot("deleteLater()");
        QObject::connect(&sender, SIGNAL(objectNameChanged(QString)), &receiver,
                         SLOT(deleteLater()), Qt::QueuedConnection);
        QObject::connect(
                &sender, &QObject::objectNameChanged, &receiver, [](const QString &) { },
                Qt::QueuedConnection);
        QObject::connect(&sender, &QObject::objectNameChanged, &memberReceiver, member,
                         Qt::QueuedConnection);
        layoutProbe() = &probe;
        sender.setObjectName(QStringLiteral("sonde-layout-check"));
        QCoreApplication::sendPostedEvents(&receiver, QEvent::MetaCall);
        QCoreApplication::sendPostedEvents(&memberReceiver, QEvent::MetaCall);
        layoutProbe() = nullptr;
        if (probe.seen != 3 || probe.matched != 3) {
            return QStringLiteral("this Qt's queued calls aren't laid out as Sonde expects "
                                  "(read back %1 of 3)")
                    .arg(probe.matched);
        }
        memberLayoutRead() = probe.memberMatched;
        // The looked-up tables are trusted when the check's calls had one of them: then the
        // names and the arithmetic are right for this Qt. From Qt 6.11 the check's calls are
        // QQueuedMetaCallEvents, and only blocking calls are QMetaCallEvents.
        const std::array<const void *, 2> found = metaCallVtables();
        const bool trusted = probe.vtable == found.at(0) || probe.vtable == found.at(1);
        queuedCallVtables().at(0).store(probe.vtable, std::memory_order_relaxed);
        queuedCallVtables().at(1).store(trusted ? found.at(0) : nullptr, std::memory_order_relaxed);
        queuedCallVtables().at(2).store(trusted ? found.at(1) : nullptr, std::memory_order_relaxed);
        return { };
    }();
    layoutChecked().store(problem.isEmpty());
    memberSlotsReadable().store(problem.isEmpty() && memberLayoutRead()
                                && !forcedMemberProblem().load());
    return problem;
}

// --- QML (design 0095) ------------------------------------------------------------

/// @brief QML's own call, which the wrapper replaced; written on the main thread only.
std::atomic<DeclarativeSignalEmitted> &qmlCall()
{
    static std::atomic<DeclarativeSignalEmitted> call{ nullptr };
    return call;
}

/// @brief Sonde's wrapper of QtCore's call into QML (design 0095): begins the emission
///        before QML runs its handlers and bindings, so what they emit is nested inside it.
///        With `slots`, the handlers are one delivery (design 0103, section 6).
// QtCore's DeclarativeSignalEmitted: its parameters can't be const.
// NOLINTNEXTLINE(misc-const-correctness)
void qmlSignalEmitted(QAbstractDeclarativeData *data, QObject *sender, int signalIndex, void **argv)
{
    bool begun = false;
    if (isSondesSet(signalSpyCallbackSet()->load(std::memory_order_acquire))) {
        takePending(nullptr, -1);
        begun = beginEmission(sender, signalIndex, argv);
    }
    const DeclarativeSignalEmitted qml = qmlCall().load(std::memory_order_acquire);
    std::vector<SpyFrame> &stack = spyStack();
    const std::size_t at = stack.size();
    if (begun && qml && slotRecorders().load(std::memory_order_relaxed) > 0
        && !stack.back().numbers.isEmpty() && !SignalCapture::recording()) {
        const SpyFrame &emission = stack.back();
        SpyFrame frame{ FrameKind::Delivery, sender, -1, emission.epoch, { }, emission.loopLevel };
        DeliveryStart common;
        for (const FrameEntry &entry : emission.numbers) {
            if (!entry.counter->slotLog || entry.counter->ended.load())
                continue;
            if (common.connection.isEmpty()) {
                common.signal = { sender, signalIndex };
                common.objectId = idFor(sender);
                common.description = describeAnywhere(sender);
                common.connection = QStringLiteral("qml");
                common.thread = currentThreadName();
            }
            common.followed = entry.hops > 0;
            frame.numbers.append({ entry.counter, 0, entry.hops,
                                   startDelivery(*entry.counter, common, entry.number, entry.number,
                                                 entry.hops) });
            frame.numbers.back().number = frame.numbers.back().delivery->number;
        }
        if (!frame.numbers.isEmpty()) {
            stack.push_back(std::move(frame));
            qml(data, sender, signalIndex, argv);
            if (stack.size() > at && stack.at(at).kind == FrameKind::Delivery) {
                const SpyFrame done = std::move(stack.at(at));
                popTo(stack, at);
                endDeliveries(done);
            }
            pendingBegin() = { sender, signalIndex };
            return;
        }
    }
    if (qml)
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
    SignalSpyCallbacks *ours = m_slotUsers > 0 ? spySlotCallbacks() : spyCallbacks();
    if ((free != nullptr && free != inertCallbacks())
        || !installed->compare_exchange_strong(free, ours, std::memory_order_acq_rel)) {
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
        SignalSpyCallbacks *ours = installed->load(std::memory_order_acquire);
        if (isSondesSet(ours))
            installed->compare_exchange_strong(ours, inertCallbacks(), std::memory_order_acq_rel);
    }
}

void SpyRegistry::addSlotUser()
{
    if (m_slotUsers++ == 0) {
        slotRecorders().fetch_add(1, std::memory_order_relaxed);
        if (std::atomic<SignalSpyCallbacks *> *installed = signalSpyCallbackSet()) {
            SignalSpyCallbacks *plain = spyCallbacks();
            installed->compare_exchange_strong(plain, spySlotCallbacks(),
                                               std::memory_order_acq_rel);
        }
    }
}

void SpyRegistry::removeSlotUser()
{
    if (m_slotUsers == 0)
        return;
    --m_slotUsers;
    if (m_slotUsers > 0)
        return;
    slotRecorders().fetch_sub(1, std::memory_order_relaxed);
    if (std::atomic<SignalSpyCallbacks *> *installed = signalSpyCallbackSet()) {
        SignalSpyCallbacks *withSlots = spySlotCallbacks();
        installed->compare_exchange_strong(withSlots, spyCallbacks(), std::memory_order_acq_rel);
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
    QList<QMetaObject::Connection> gone; // disconnected after the lock: Qt locks too
    {
        const std::unique_lock locker(lock);
        const auto drop = [this, trace, &gone](QObject *key, QList<SpyTarget> &list) {
            list.removeIf([this, trace, key, &gone](const SpyTarget &t) {
                if (t.trace.get() != trace)
                    return false;
                if (t.gone) {
                    gone << t.gone;
                    dropOwn({ key, 0 });
                }
                return true;
            });
        };
        if (sender) {
            const auto it = targets.find(sender);
            if (it != targets.end()) {
                drop(sender, *it);
                if (it->isEmpty())
                    targets.erase(it);
            }
        } else {
            for (auto it = targets.begin(); it != targets.end();) {
                drop(it.key(), *it);
                it = it->isEmpty() ? targets.erase(it) : std::next(it);
            }
        }
    }
    for (const QMetaObject::Connection &c : std::as_const(gone))
        QObject::disconnect(c);
}

void SpyRegistry::dropOwn(const SignalKey &key)
{
    const auto it = own.find(key);
    if (it != own.end() && --*it <= 0)
        own.erase(it);
}

void SpyRegistry::addFollowed(QObject *sender, const std::shared_ptr<TraceCounter> &trace,
                              int signalIndex, const QMetaMethod &signal)
{
    const auto addTo = [&](bool *added) {
        // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-avoid-unchecked-container-access): inserts
        QList<SpyTarget> &list = targets[sender];
        for (SpyTarget &target : list) {
            if (target.trace == trace && target.kind == SpyTarget::Kind::Followed) {
                if (!target.slotOf.contains(signalIndex)) {
                    target.slotOf.insert(signalIndex, static_cast<int>(target.methods.size()));
                    target.methods << signal;
                }
                return &target;
            }
        }
        *added = true;
        list.append({ trace,
                      nullptr,
                      { { signalIndex, 0 } },
                      SpyTarget::Kind::Followed,
                      { signal },
                      { } });
        return &list.last();
    };
    {
        const std::unique_lock locker(lock);
        bool added = false;
        addTo(&added);
        if (!added)
            return;
    }
    // ~QObject emits destroyed() only when something is connected to it, and the entry
    // must go before another object is made at the same address. Connected outside the
    // lock, which the handler takes; on the emitting thread, which Qt allows.
    QMetaObject::Connection gone = QObject::connect(
            sender, &QObject::destroyed, [sender] { SpyRegistry::get().dropUntraced(sender); });
    const std::unique_lock locker(lock);
    bool added = false;
    SpyTarget *target = addTo(&added);
    if (target->gone || added) {
        // Removed and added again meanwhile (the trace ended): keep nothing of it.
        if (added)
            targets.find(sender)->removeLast();
        if (const auto it = targets.find(sender); it != targets.end() && it->isEmpty())
            targets.erase(it);
        QObject::disconnect(gone);
        return;
    }
    target->gone = std::move(gone);
    // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-avoid-unchecked-container-access): inserts
    ++own[{ sender, 0 }];
}

void SpyRegistry::dropUntraced(const QObject *sender)
{
    QList<std::shared_ptr<TraceCounter>> logs;
    {
        const std::unique_lock locker(lock);
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast): only a key
        const auto it = targets.find(const_cast<QObject *>(sender));
        if (it == targets.end())
            return;
        it->removeIf([this, sender, &logs](const SpyTarget &t) {
            if (t.kind == SpyTarget::Kind::Traced)
                return false;
            if (t.gone)
                dropOwn({ sender, 0 }); // the connection goes with the object
            logs << t.trace;
            return true;
        });
        if (it->isEmpty())
            targets.erase(it);
    }
    for (const std::shared_ptr<TraceCounter> &counter : std::as_const(logs)) {
        if (counter->slotLog)
            counter->slotLog->forget(sender);
    }
}

/// @brief The traces: running ones, and the summaries of recent ones.
struct Traces
{
    QPointer<EventSource> events; ///< The "signals" source; parent of the traces.
    std::shared_ptr<SignalSink> sink; ///< The same, for other threads.
    QMap<int, QPointer<Trace>> active; ///< Running traces by id.
    QMap<int, TraceSummary> ended; ///< Summaries of the last kKeptEnded traces.
    /// @brief signal_trace_stop calls waiting while their trace ends (design 0126).
    QMap<int, QList<ToolCall>> stopping;
    int nextId = 1; ///< Id of the next trace.

    /// @brief Moves trace @p id to the ended ones, and answers the calls stopping it.
    void finished(int id, const TraceSummary &summary)
    {
        active.remove(id);
        ended.insert(id, summary);
        while (ended.size() > kKeptEnded)
            ended.erase(ended.begin());
        const QList<ToolCall> calls = stopping.take(id);
        for (const ToolCall &call : calls)
            call.finish(ToolResult::structured(summary.json).setMessage(summary.message));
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

/// @brief What a trace asked to record slots says of them: appended to @p text, and returned
///        for the structured result.
QJsonObject slotsReply(const Trace &trace, QString *text)
{
    if (const SlotLog *log = trace.slotLog()) {
        *text += QStringLiteral("\nSlots: recorded, each under the emission that caused it. ")
                + kDirectFunctorGap;
        if (!log->queuedOn()) {
            *text +=
                    QStringLiteral(" Queued deliveries aren't recorded: %1.").arg(log->queuedWhy());
        }
        return { { QStringLiteral("recorded"), true },
                 { QStringLiteral("queued"), log->queuedOn() } };
    }
    *text += QStringLiteral("\nSlots: not recorded (%1).").arg(trace.slotsWhy());
    return { { QStringLiteral("recorded"), false }, { QStringLiteral("why"), trace.slotsWhy() } };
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
    options.namesLimit = server.limits().guiResponseTimeout;
    const QString spec = args.value(QStringLiteral("object")).toString();
    if (spec != QLatin1String("all")) {
        const auto root = find(spec);
        if (!root)
            return ToolResult::error(root.error().message);
        if (Detail::asStandIn(*root))
            return ToolResult::error(Detail::hasNoSignals(*root)); // design 0165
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
    options.recordSlots = args.value(QStringLiteral("slots")).toBool();
    options.sink = traces->sink;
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
    QJsonObject slotsJson;
    if (options.recordSlots)
        slotsJson = slotsReply(*trace, &text);
    if (!leftOut.isEmpty())
        text += QStringLiteral("\nLeft out: ") + leftOut.join(QStringLiteral("; "));
    if (requested > kMaxDurationMs)
        text += QStringLiteral("\ndurationMs was limited to %1.").arg(kMaxDurationMs);
    QJsonObject result{ { QStringLiteral("trace"), options.id },
                        { QStringLiteral("objects"), trace->objectCount() },
                        { QStringLiteral("connections"), trace->connectionCount() },
                        { QStringLiteral("otherThreads"), trace->otherThreadCount() },
                        { QStringLiteral("overLimit"), trace->overLimitCount() },
                        { QStringLiteral("durationMs"), options.durationMs },
                        { QStringLiteral("order"),
                          trace->spied() ? QStringLiteral("began") : QStringLiteral("heard") },
                        { QStringLiteral("lastSequence"), static_cast<qint64>(last) } };
    if (options.recordSlots)
        result.insert(QStringLiteral("slots"), slotsJson);
    return ToolResult::structured(result).setMessage(text);
}

/// @brief What signal_trace_stop answers for trace @p id, which isn't running.
ToolResult endedTrace(const std::shared_ptr<Traces> &traces, int id)
{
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

/// @brief The signal_trace_stop tool. Answered when the trace has ended, which may wait for
///        another thread's connections (design 0126).
void signalTraceStop(const ToolCall &call, const std::shared_ptr<Traces> &traces)
{
    const int id = call.arguments().value(QStringLiteral("trace")).toInt();
    if (const QPointer<Trace> trace = traces->active.value(id); trace) {
        // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-avoid-unchecked-container-access): inserts
        traces->stopping[id] << call; // answered by finished(), perhaps at once
        trace->end(QStringLiteral("stopped"));
        return;
    }
    call.finish(endedTrace(traces, id));
}

} // namespace

QJsonObject slotsProperty()
{
    return Schema::property(JsonType::Boolean,
                            QStringLiteral("Also record the slots each signal ran."));
}

// --- Slots for signal_watch (design 0103, section 1) -------------------------------

namespace SlotRecording {

/// @brief A watch's slot records: its counter and log, while its targets are registered.
class WatchSlots
{
public:
    std::shared_ptr<TraceCounter> counter; ///< Numbers its emissions and deliveries.
    std::shared_ptr<SlotLog> log; ///< What its slots ran.
    QObject *sender = nullptr; ///< The watched object, as a key only.
    QString objectId; ///< The watched object's id.
    bool stopped = false; ///< Stopped once.
};

std::shared_ptr<WatchSlots> startWatch(int watch, QObject *sender,
                                       const QList<QMetaMethod> &signalList,
                                       const std::shared_ptr<SignalSink> &sink, QString *why)
{
    SpyRegistry &registry = SpyRegistry::get();
    if (QString busy = registry.acquire(); !busy.isEmpty()) {
        *why = std::move(busy);
        return nullptr;
    }
    auto records = std::make_shared<WatchSlots>();
    records->counter = std::make_shared<TraceCounter>();
    records->log = std::make_shared<SlotLog>(watch, true, sink, records->counter.get(),
                                             metaCallLayoutProblem());
    records->counter->slotLog = records->log;
    records->sender = sender;
    records->objectId = idFor(sender);
    SpyTarget target{ records->counter, nullptr, { }, SpyTarget::Kind::Watched, signalList, { } };
    for (int i = 0; i < signalList.size(); ++i)
        target.slotOf.insert(::Sonde::signalIndexOf(signalList.at(i)), i);
    registry.addSlotUser();
    registry.add(sender, std::move(target));
    return records;
}

void stopWatch(WatchSlots &records)
{
    if (std::exchange(records.stopped, true))
        return;
    records.counter->ended.store(true);
    SpyRegistry &registry = SpyRegistry::get();
    registry.remove(records.counter.get());
    registry.removeSlotUser();
    registry.release();
}

void nameUnseen(const WatchSlots &records, const QPointer<QObject> &sender,
                const QPointer<QThread> &thread, QObject *context, std::chrono::milliseconds limit,
                std::function<void(const QStringList &)> done)
{
    std::vector<UnseenSignal> unseen = records.log->unseenSignals();
    unseen.erase(std::remove_if(unseen.begin(), unseen.end(),
                                [&records](const UnseenSignal &u) {
                                    return u.objectId != records.objectId;
                                }),
                 unseen.end());
    const QList<Detail::ConnectionRequest> requests =
            unseenRequests(unseen, [&sender, &thread](const QObject *) {
                Detail::ConnectionRequest request;
                request.sender = sender;
                request.thread = thread;
                return request;
            });
    Detail::readConnections(requests, context, limit,
                            [log = records.log, unseen, done = std::move(done)](
                                    const QList<Detail::ConnectionAnswer> &answers) {
                                // The watch's line names the object: the note gives its id.
                                done(unseenLines(matchUnseen(*log, unseen, answers),
                                                 [](const QString &id) { return id; }));
                            });
}

QString watchCounts(const WatchSlots &records)
{
    // The watched signal's own counts: what its connections were, and how many of their
    // deliveries no hook saw (section 8), so that none recorded isn't read as none run.
    qint64 emitted = 0;
    qint64 unseen = 0;
    bool atMost = false;
    const auto counts = records.log->signalCounts();
    for (const SignalSlots &c : counts) {
        if (c.objectId != records.objectId)
            continue;
        emitted += c.emitted;
        unseen += c.unseen();
        atMost = atMost || c.atMost;
    }
    QString text = QStringLiteral("slots: %1 deliveries recorded, %2 only counted, %3%4 not "
                                  "seen over %5 emission(s)")
                           .arg(records.log->deliveriesRecorded())
                           .arg(records.log->notRecorded())
                           .arg(atMost ? QStringLiteral("at most ") : QString())
                           .arg(unseen)
                           .arg(emitted);
    if (!records.log->queuedOn())
        text += QStringLiteral(" (queued ones not recorded: %1)").arg(records.log->queuedWhy());
    return text;
}

std::pair<qint64, qint64> watchEmission(const WatchSlots &records, const QObject *sender,
                                        int signalIndex)
{
    const std::vector<SpyFrame> &stack = spyStack();
    for (std::size_t i = stack.size(); i-- > 0;) {
        const SpyFrame &frame = stack.at(i);
        if (frame.kind != FrameKind::Emission || frame.object != sender
            || frame.index != signalIndex) {
            continue;
        }
        for (const FrameEntry &entry : frame.numbers) {
            if (entry.counter == records.counter) {
                return { entry.number,
                         enclosingEmission(stack, i, records.counter.get(), frame.epoch) };
            }
        }
        break;
    }
    return { 0, 0 };
}

void ownConnection(const QObject *sender, int signalIndex, int delta)
{
    SpyRegistry &registry = SpyRegistry::get();
    const std::unique_lock lock(registry.lock);
    // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-avoid-unchecked-container-access): inserts
    int &count = registry.own[{ sender, signalIndex }];
    count += delta;
    if (count <= 0)
        registry.own.remove({ sender, signalIndex });
}

void ownReceiver(const QObject *receiver, int delta)
{
    SpyRegistry &registry = SpyRegistry::get();
    const std::unique_lock lock(registry.lock);
    // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-avoid-unchecked-container-access): inserts
    int &count = registry.ownReceivers[receiver];
    count += delta;
    if (count <= 0)
        registry.ownReceivers.remove(receiver);
}

bool isOwnReceiver(const QObject *receiver)
{
    SpyRegistry &registry = SpyRegistry::get();
    const std::shared_lock lock(registry.lock);
    return registry.ownReceivers.contains(receiver);
}

int signalIndexOf(const QMetaMethod &signal)
{
    return ::Sonde::signalIndexOf(signal);
}

QString directGap()
{
    return kDirectFunctorGap;
}

void forceLayoutProblemForTest(const QString &problem)
{
    forcedLayoutProblem() = problem;
    layoutChecked().store(false);
    memberSlotsReadable().store(false);
    if (problem.isEmpty())
        metaCallLayoutProblem();
}

void forceMemberSlotProblemForTest(bool problem)
{
    forcedMemberProblem().store(problem);
    memberSlotsReadable().store(false);
    metaCallLayoutProblem();
}

void registerEventNotify()
{
    if (eventNotifyRegistered().exchange(true))
        return;
    QInternal::registerCallback(QInternal::EventNotifyCallback, &eventNotify);
}

namespace {
/// @brief Whether registerAtLoad() registered the callback.
std::atomic<bool> &registeredAtLoadFlag()
{
    static std::atomic<bool> registered{ false };
    return registered;
}
} // namespace

bool registeredAtLoad()
{
    return registeredAtLoadFlag().load();
}

namespace {

/// @brief Registers the callback as the library loads, before main() and any thread the
///        application starts, if the environment says the server will listen: Qt's table
///        of callbacks has no lock, and every thread reads it for every event (design 0120).
///        Elsewhere it is registered when the signal tools are installed, as before.
void registerAtLoad()
{
    // The variables listenFromEnvironment() listens on.
    if (qEnvironmentVariable("SONDE_LOCAL").trimmed().isEmpty()
        && qEnvironmentVariable("SONDE_HTTP").trimmed().isEmpty()) {
        return;
    }
    registerEventNotify();
    registeredAtLoadFlag().store(true);
}
} // namespace

QJsonValue slotObjectFunction(const void *slotObject, bool memberReadable)
{
    return slotFunctionNameWith(slotObject, memberReadable);
}

bool isSondesReceiver(const QObject *receiver, int methodIndex)
{
    return isSondes(receiver, methodIndex);
}

int connectionCount(const QObject *sender, const QMetaMethod &signal)
{
    return receiversOf(sender, signal);
}

} // namespace SlotRecording

void installSignalTraceTools(Server &server, EventSource *events,
                             const std::shared_ptr<SignalSink> &sink)
{
    const auto traces = std::make_shared<Traces>();
    traces->events = events;
    traces->sink = sink;

    ToolDefinition trace;
    trace.name = QStringLiteral("signal_trace_start");
    trace.profile = ToolProfile::Observe;
    trace.title = QStringLiteral("Trace signals");
    trace.description = QStringLiteral(
            "Record every signal an object and those below it emit: to see what fires "
            "when you act.");
    trace.inputSchema = Schema::object(
            {
                    { QStringLiteral("object"),
                      Schema::property(JsonType::String,
                                       QStringLiteral("Object spec of the root, or 'all'.")) },
                    { QStringLiteral("depth"),
                      Schema::property(JsonType::Integer,
                                       QStringLiteral("Levels below the root.")) },
                    { QStringLiteral("signals"),
                      Schema::property(JsonType::String,
                                       QStringLiteral("Only signals matching this regex, e.g. "
                                                      "'clicked|.*Changed'.")) },
                    { QStringLiteral("exclude"),
                      Schema::property(JsonType::String,
                                       QStringLiteral("Leave out signals matching this regex.")) },
                    { QStringLiteral("durationMs"),
                      Schema::property(JsonType::Integer,
                                       QStringLiteral("Ends by itself after this.")) },
                    { QStringLiteral("slots"), slotsProperty() },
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
            "End a trace; return each signal that fired, by object, with its count, first "
            "and last emission.");
    stop.inputSchema = Schema::object(
            { { QStringLiteral("trace"),
                Schema::property(JsonType::Integer, QStringLiteral("From signal_trace_start.")) } },
            { QStringLiteral("trace") });
    server.addAsyncTool(stop, [traces](const ToolCall &call) { signalTraceStop(call, traces); });
}

} // namespace Sonde

namespace {
/// @brief Sonde::SlotRecording::registerAtLoad(), by a name Q_CONSTRUCTOR_FUNCTION can take.
void sondeRegisterEventNotifyAtLoad()
{
    Sonde::SlotRecording::registerAtLoad();
}
} // namespace
Q_CONSTRUCTOR_FUNCTION(sondeRegisterEventNotifyAtLoad)
