/// @file signaltools.cpp
/// @brief The signal_watch / signal_unwatch tools: signal emissions as events.
///        Also the argument capture they share with signal_trace_start (signaltrace.cpp).

#include "eventsource_p.h"
#include "eventstack_p.h"
#include "objectspec_p.h"
#include "server_p.h"
#include "signalcapture_p.h"
#include "standin_p.h"
#include "threadport_p.h"
#include "valuebudget_p.h"
#include "visibility_p.h"

#include <sonde/eventsource.h>
#include <sonde/introspectiontools.h>
#include <sonde/objecttree.h>
#include <sonde/schema.h>

#include <QtCore/QItemSelection>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QMap>
#include <QtCore/QMetaMethod>
#include <QtCore/QPersistentModelIndex>
#include <QtCore/QPointer>
#include <QtCore/QThread>

#include <atomic>
#include <memory>
#include <mutex>

namespace Sonde {

using namespace ObjectTree;

namespace SignalCapture {

namespace {

/// @brief Whether @p type is a model index or a selection, which hold pointers into a
///        model and so are converted when captured (design 0082).
bool isModelValue(QMetaType type)
{
    return type == QMetaType::fromType<QModelIndex>()
            || type == QMetaType::fromType<QPersistentModelIndex>()
            || type == QMetaType::fromType<QItemSelection>()
            || type == QMetaType::fromType<QItemSelectionRange>();
}

} // namespace

QVariantList arguments(const QMetaMethod &signal, void *const *argv)
{
    // destroyed(QObject*) passes the object whose destructor is running.
    const bool dying = signal.methodSignature() == QByteArrayView("destroyed(QObject*)");
    QVariantList args;
    for (int i = 0; i < signal.parameterCount(); ++i) {
        const QMetaType type = signal.parameterMetaType(i);
        // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-pointer-arithmetic): Qt's argv convention, i + 1 <= parameterCount
        const void *arg = argv[i + 1];
        if (!type.isValid()) {
            args << QStringLiteral("<%1>").arg(QString::fromLatin1(signal.parameterTypeName(i)));
        } else if (type.flags() & QMetaType::PointerToQObject) {
            QObject *object = *static_cast<QObject *const *>(arg);
            if (dying) {
                // A QPointer to an object being destroyed touches data its destructor has
                // already freed (found by the chaos test, design 0029): only its id.
                args << QVariant(object ? idFor(object) : QString());
            } else {
                // Kept as a guarded pointer: by the time it is described, the object may be gone.
                args << QVariant::fromValue(QPointer<QObject>(object));
            }
        } else if (isModelValue(type)) {
            // An index points into its model, which may have changed by the time the
            // arguments are described: the cell is written now, on the emitting thread,
            // as the signal describes it (design 0082).
            args << QVariant::fromValue(variantToJson(QVariant(type, arg)));
        } else {
            args << QVariant(type, arg);
        }
    }
    return args;
}

QJsonArray toJson(const QVariantList &args, QStringList *texts)
{
    QJsonArray values;
    ValueBudget budget; // one emission's arguments (design 0092)
    for (const QVariant &arg : args) {
        QJsonValue v;
        if (arg.metaType() == QMetaType::fromType<QPointer<QObject>>()) {
            QObject *o = arg.value<QPointer<QObject>>().data();
            v = o ? variantToJson(QVariant::fromValue(o)) : QJsonValue::Null;
        } else {
            v = variantToJson(arg, budget);
        }
        values.append(v);
        if (texts)
            *texts << jsonText(v);
    }
    return values;
}

bool &recording()
{
    thread_local bool flag = false;
    return flag;
}

} // namespace SignalCapture

namespace {

/// @brief Most watches that can be active at once.
constexpr int kMaxWatches = 64;

/// @brief Name of the event source the emissions go to.
constexpr QLatin1StringView kSourceName("signals");

/// @brief Where the watchers' events go: shared by the source and its watchers, which can
///        outlive it (Watches::letGo()).
using Sink = SignalSink;

/// @brief The schema of the events' data, for each of its categories: an emission of a
///        watched signal (the signal's name), "destroyed", "trace" and "trace_end"
///        (signaltrace.cpp).
// One schema of every category's fields, as one table: splitting it would hide which
// fields the categories share.
QJsonObject signalsDataSchema() // NOLINT(readability-function-size)
{
    using Schema::property;
    const QJsonObject row = Detail::closedObject(
            { { QStringLiteral("object"), property(JsonType::String, QStringLiteral("Its id.")) },
              { QStringLiteral("description"),
                property(JsonType::String, QStringLiteral("The object, briefly.")) },
              { QStringLiteral("signal"),
                property(JsonType::String, QStringLiteral("Signature.")) },
              { QStringLiteral("count"),
                property(JsonType::Integer, QStringLiteral("Emissions.")) },
              { QStringLiteral("first"),
                property(JsonType::Integer, QStringLiteral("Number of the first.")) },
              { QStringLiteral("last"),
                property(JsonType::Integer, QStringLiteral("Number of the last.")) },
              { QStringLiteral("recorded"),
                property(JsonType::Integer, QStringLiteral("How many became events.")) },
              { QStringLiteral("capped"),
                property(JsonType::Boolean,
                         QStringLiteral("More were emitted than its share of events.")) },
              { QStringLiteral("followed"),
                property(JsonType::Boolean, QStringLiteral("Reached across a queued hop.")) },
              { QStringLiteral("connected"),
                property(JsonType::Integer,
                         QStringLiteral("With slots: connections at its last emission.")) },
              { QStringLiteral("unseen"),
                property(JsonType::Integer,
                         QStringLiteral("With slots: deliveries not seen, over its emissions.")) },
              { QStringLiteral("atMost"),
                property(JsonType::Boolean, QStringLiteral("unseen is an upper bound.")) } },
            { QStringLiteral("object"), QStringLiteral("description"), QStringLiteral("signal"),
              QStringLiteral("count"), QStringLiteral("first"), QStringLiteral("last"),
              QStringLiteral("recorded"), QStringLiteral("capped") });
    const QJsonObject slotRow = Detail::closedObject(
            { { QStringLiteral("object"), property(JsonType::String, QStringLiteral("Its id.")) },
              { QStringLiteral("description"),
                property(JsonType::String, QStringLiteral("The receiver, briefly.")) },
              { QStringLiteral("slot"), property(JsonType::String, QStringLiteral("The slot.")) },
              { QStringLiteral("function"),
                Schema::anyProperty(QStringLiteral("A function's name, or its module and "
                                                   "offset.")) },
              { QStringLiteral("connection"),
                property(JsonType::String, QStringLiteral("direct, queued, blocking or qml.")) },
              { QStringLiteral("count"),
                property(JsonType::Integer, QStringLiteral("Deliveries.")) },
              { QStringLiteral("first"),
                property(JsonType::Integer, QStringLiteral("Number of the first.")) },
              { QStringLiteral("last"),
                property(JsonType::Integer, QStringLiteral("Number of the last.")) },
              { QStringLiteral("thread"),
                property(JsonType::String, QStringLiteral("Where it ran last.")) },
              { QStringLiteral("ms"), property(JsonType::Number, QStringLiteral("Time in it.")) } },
            { QStringLiteral("object"), QStringLiteral("description"), QStringLiteral("slot"),
              QStringLiteral("connection"), QStringLiteral("count"), QStringLiteral("first"),
              QStringLiteral("last"), QStringLiteral("thread"), QStringLiteral("ms") });
    QJsonObject properties{
        { QStringLiteral("watch"),
          property(JsonType::Integer,
                   QStringLiteral("signal_watch's id: its emissions, and "
                                  "\"destroyed\" when its object goes.")) },
        { QStringLiteral("trace"),
          property(JsonType::Integer,
                   QStringLiteral("signal_trace_start's id: \"trace\" and "
                                  "\"trace_end\".")) },
        { QStringLiteral("emission"),
          property(JsonType::Integer,
                   QStringLiteral("\"trace\": the emission's number in the "
                                  "trace.")) },
        { QStringLiteral("in"),
          property(JsonType::Integer,
                   QStringLiteral("\"trace\": the emission it happened inside, "
                                  "on the same thread (design 0086).")) },
        { QStringLiteral("order"),
          property(JsonType::String,
                   QStringLiteral("\"trace_end\": \"began\" or \"heard\" "
                                  "(design 0086).")) },
        { QStringLiteral("object"),
          property(JsonType::String, QStringLiteral("Id of the object that emitted.")) },
        { QStringLiteral("signal"),
          property(JsonType::String, QStringLiteral("The signal's signature.")) },
        { QStringLiteral("arguments"),
          Schema::arrayProperty({ }, QStringLiteral("Its arguments, as JSON.")) },
        { QStringLiteral("reason"),
          property(JsonType::String, QStringLiteral("\"trace_end\": why the trace ended.")) },
        { QStringLiteral("emissions"),
          property(JsonType::Integer, QStringLiteral("\"trace_end\": emissions counted.")) },
        { QStringLiteral("recorded"),
          property(JsonType::Integer,
                   QStringLiteral("\"trace_end\": emissions recorded as events.")) },
        { QStringLiteral("notRecorded"),
          property(JsonType::Integer,
                   QStringLiteral("\"trace_end\": emissions over the limits.")) },
        { QStringLiteral("signals"),
          Schema::arrayProperty(row,
                                QStringLiteral("\"trace_end\": counts by object "
                                               "and signal; at most 200.")) },
        { QStringLiteral("destroyed"),
          Schema::arrayProperty(property(JsonType::String, { }),
                                QStringLiteral("\"trace_end\": objects destroyed during it.")) },
        // The slots each signal ran (design 0103).
        { QStringLiteral("delivery"),
          property(JsonType::Integer,
                   QStringLiteral("A slot run: its number, from the emissions' "
                                  "counter.")) },
        { QStringLiteral("from"),
          Schema::anyProperty(QStringLiteral("A delivery's emission, or null when "
                                             "not tied (see note).")) },
        { QStringLiteral("slot"),
          Schema::anyProperty(QStringLiteral("The slot's signature, or null for a "
                                             "function.")) },
        { QStringLiteral("function"),
          Schema::anyProperty(QStringLiteral("A function's name, or its module and "
                                             "offset.")) },
        { QStringLiteral("connection"),
          property(JsonType::String, QStringLiteral("direct, queued, blocking or qml.")) },
        { QStringLiteral("thread"),
          property(JsonType::String, QStringLiteral("The thread it ran on.")) },
        { QStringLiteral("at"),
          property(JsonType::Number,
                   QStringLiteral("When it began: ms since the trace started.")) },
        { QStringLiteral("ms"),
          property(JsonType::Number, QStringLiteral("How long a delivery took.")) },
        { QStringLiteral("uncertain"),
          property(JsonType::String, QStringLiteral("Why a delivery's tie may be wrong.")) },
        { QStringLiteral("note"),
          property(JsonType::String, QStringLiteral("Why from is null; or a limit reached.")) },
        { QStringLiteral("followed"),
          property(JsonType::Boolean, QStringLiteral("An emission reached across a queued hop.")) },
        { QStringLiteral("deliveries"),
          property(JsonType::Integer, QStringLiteral("\"trace_end\": deliveries counted.")) },
        { QStringLiteral("deliveriesRecorded"),
          property(JsonType::Integer,
                   QStringLiteral("\"trace_end\": deliveries recorded as events.")) },
        { QStringLiteral("slots"),
          Schema::arrayProperty(slotRow,
                                QStringLiteral("\"trace_end\": by receiver and "
                                               "slot; at most 200.")) },
    };
    properties.insert(QStringLiteral("through"), Detail::throughProperty());
    // The code behind a watch's emission (design 0150).
    const QJsonObject stack = Detail::eventStackProperties();
    for (auto it = stack.begin(); it != stack.end(); ++it)
        properties.insert(it.key(), it.value());
    return Detail::closedObject(
            properties, { },
            QStringLiteral(
                    "By category: a watched signal's name (watch, object, signal, "
                    "arguments, by), \"visibility\" (the same, of a widget; arguments: "
                    "shown, hidden or deleted), \"destroyed\" (watch), \"trace\" (trace, emission, "
                    "object, signal, arguments; or a delivery), \"delivery\" (a "
                    "watch's), \"trace_end\" (the trace's summary)."));
}

/// @brief The "signals" source: lets go of its sink before anything of it goes.
class SignalsSource : public EventSource
{
public:
    /// @brief Creates the source, which @p sink then points at.
    explicit SignalsSource(std::shared_ptr<Sink> sink)
        : EventSource(QString(kSourceName),
                      QStringLiteral("emissions of signals watched with signal_watch")),
          m_sink(std::move(sink))
    {
        Detail::setEventDataSchema(this, signalsDataSchema());
        m_sink->events = this;
    }
    Q_DISABLE_COPY_MOVE(SignalsSource)
    /// @brief Waits for an emission in progress, then no more reach this source.
    ~SignalsSource() override
    {
        const std::scoped_lock lock(m_sink->mutex);
        m_sink->events = nullptr;
    }

private:
    std::shared_ptr<Sink> m_sink; ///< Shared with the watchers.
};

/// @brief Turns each emission of one signal of one object into an event.
///
/// This is the technique QSignalSpy uses (QtTest can't be a dependency of
/// Core): the class has no Q_OBJECT, connects the signal to the first method
/// index after QObject's own, and handles calls to that index in
/// qt_metacall(), where @c argv holds pointers to the signal's arguments.
/// The connection is direct, so the arguments are read while they are valid.
/// A worker thread can emit a signal of an object of the server's thread: then
/// the arguments are copied there and the event is made on this object's thread.
/// An object of another thread (design 0059) has its event made on the emitting
/// thread: making it touches no object, and emitEvent() is thread-safe, so it
/// is recorded even while the server's thread is blocked.
class SignalWatcher : public QObject
{
public:
    /// @brief Connects @p signal of @p sender; emissions go to @p events, through @p sink,
    ///        as watch @p watch.
    SignalWatcher(int watch, QObject *sender, const QMetaMethod &signal, EventSource *events,
                  std::shared_ptr<Sink> sink)
        : QObject(events),
          m_watch(watch),
          m_signal(signal),
          m_signalIndex(SlotRecording::signalIndexOf(signal)),
          m_senderKey(sender),
          m_senderGuard(sender),
          m_senderThread(sender->thread()),
          m_sink(std::move(sink)),
          m_stacksWanted(Detail::stacksWanted(events)),
          m_sender(describeBrief(sender)),
          m_senderId(idFor(sender)),
          m_otherThread(sender->thread() != events->thread())
    {
        if (const QString thread = threadOf(sender); !thread.isEmpty())
            m_sender += QStringLiteral(" (thread %1)").arg(thread);
    }

    /// @brief Connects the signal of @p sender to this watcher. On @p sender's thread when it
    ///        is another than this watcher's (design 0061's follow-up): that thread may be
    ///        emitting, and only connecting there orders this watcher's construction before
    ///        its first call. @return Whether it is connected.
    bool connectTo(QObject *sender)
    {
        m_connection = QMetaObject::connect(sender, m_signal.methodIndex(), this,
                                            QObject::staticMetaObject.methodCount(),
                                            Qt::DirectConnection, nullptr);
        if (m_connection && !m_counted.exchange(true))
            SlotRecording::ownConnection(m_senderKey, m_signalIndex, 1);
        if (m_connection)
            SlotRecording::ownReceiver(this, 1);
        return static_cast<bool>(m_connection);
    }
    Q_DISABLE_COPY_MOVE(SignalWatcher)
    ~SignalWatcher() override { uncount(); }

    /// @brief The watch's slot records (design 0103); set before it is connected.
    void setSlots(std::shared_ptr<SlotRecording::WatchSlots> records)
    {
        m_slots = std::move(records);
    }

    /// @brief Whether the connection was made.
    bool isConnected() const { return static_cast<bool>(m_connection); }
    /// @brief Stops new emissions reaching this watcher, at once and from any thread.
    ///
    /// Through the connection's handle, so the sender is never touched: on another thread
    /// it may be being destroyed at this moment. Qt orders the two.
    void disconnectSender()
    {
        QObject::disconnect(m_connection);
        uncount();
    }
    /// @brief The sender; null once it has gone.
    QPointer<QObject> watched() const { return m_senderGuard; }
    /// @brief The sender's thread, as it was when the watch began; null once it is gone.
    QPointer<QThread> watchedThread() const { return m_senderThread; }
    /// @brief The watched signal's signature, e.g. "clicked(bool)".
    QString signature() const { return QString::fromLatin1(m_signal.methodSignature()); }
    /// @brief What is watched, e.g. "@0x.. QPushButton#ok clicked(bool)".
    QString what() const { return m_sender + QLatin1Char(' ') + signature(); }

    /// @brief Handles the slot this watcher was connected to; everything else goes to QObject.
    int qt_metacall(QMetaObject::Call call, int id, void **argv) override
    {
        const void *const caller = SONDE_RETURN_ADDRESS();
        id = QObject::qt_metacall(call, id, argv);
        if (id < 0)
            return id;
        if (call == QMetaObject::InvokeMetaMethod) {
            if (id == 0)
                record(argv, caller);
            --id;
        }
        return id;
    }

private:
    /// @brief Takes the connection out of the count of Sonde's own, once.
    void uncount()
    {
        if (m_counted.exchange(false)) {
            SlotRecording::ownConnection(m_senderKey, m_signalIndex, -1);
            SlotRecording::ownReceiver(this, -1);
        }
    }

    /// @brief Emits one event for an emission whose arguments are argv[1..n]; @p caller is
    ///        where Qt called this watcher from.
    void record(void **argv, const void *caller)
    {
        // With slots, the emission's number in the watch, and what it happened inside.
        const auto numbers = m_slots
                ? SlotRecording::watchEmission(*m_slots, m_senderKey, m_signalIndex)
                : std::pair<qint64, qint64>{ 0, 0 };
        // Watching the event machinery's own signals would otherwise recurse.
        const SignalCapture::Guard guard;
        if (!guard.active())
            return;
        const QVariantList args = SignalCapture::arguments(m_signal, argv);
        // On the emitting thread, inside the emission: the code that caused it is below.
        std::optional<Detail::EventStack> stack;
        if (m_stacksWanted->load()) {
            stack = Detail::EventStack::take(caller, m_senderKey,
                                             QString::fromLatin1(m_signal.name()));
        }
        if (m_otherThread || QThread::currentThread() == thread()) {
            emitRecorded(args, numbers, stack);
        } else {
            // Emitted from another thread (the object lives here, but a worker emitted the signal):
            // describe it and emit the event on this thread, where the tree may be touched.
            QMetaObject::invokeMethod(
                    this, [this, args, numbers, stack] { emitRecorded(args, numbers, stack); },
                    Qt::QueuedConnection);
        }
    }

    /// @brief Emits the event for one emission whose arguments record() captured; with
    ///        slots, @p numbers are its number and the one it happened inside. @p stack is
    ///        the emission's.
    void emitRecorded(const QVariantList &args, std::pair<qint64, qint64> numbers,
                      const std::optional<Detail::EventStack> &stack)
    {
        const SignalCapture::Guard guard;
        QStringList texts;
        const QJsonArray values = SignalCapture::toJson(args, &texts);
        const QString name = QString::fromLatin1(m_signal.name());
        const std::scoped_lock lock(m_sink->mutex);
        if (!m_sink->events)
            return; // the source has gone (a queued emission, say)
        QJsonObject data{ { QStringLiteral("watch"), m_watch },
                          { QStringLiteral("object"), m_senderId },
                          { QStringLiteral("signal"), signature() },
                          { QStringLiteral("arguments"), values } };
        if (numbers.first > 0)
            data.insert(QStringLiteral("emission"), numbers.first);
        if (numbers.second > 0)
            data.insert(QStringLiteral("in"), numbers.second);
        Detail::emitWithStack(m_sink->events, LogLevel::Info,
                              QStringLiteral("%1%2 %3(%4)")
                                      .arg(numbers.first > 0
                                                   ? QStringLiteral("#%1 ").arg(numbers.first)
                                                   : QString(),
                                           m_sender, name, texts.join(QStringLiteral(", "))),
                              name, data, stack);
    }

    int m_watch; ///< Watch id.
    QMetaMethod m_signal; ///< The watched signal.
    int m_signalIndex; ///< Its index, as Qt's callbacks give it.
    const QObject *m_senderKey; ///< The sender, as a key only.
    QPointer<QObject> m_senderGuard; ///< The sender, to read its connections (design 0126).
    /// @brief Its thread, where they are read: the sender itself isn't touched then.
    QPointer<QThread> m_senderThread;
    std::atomic<bool> m_counted{ false }; ///< Counted as one of Sonde's own connections.
    std::shared_ptr<SlotRecording::WatchSlots> m_slots; ///< With `slots` (design 0103).
    std::shared_ptr<Sink> m_sink; ///< Where emissions go: the source, while it lives.
    std::shared_ptr<const std::atomic<bool>> m_stacksWanted; ///< Emissions get stacks (0150).
    QString m_sender; ///< describeBrief() of the sender, taken when the watch started.
    QString m_senderId; ///< idFor() of the sender.
    QMetaObject::Connection m_connection; ///< To the watched signal; false if it failed.
    bool m_otherThread = false; ///< The sender lives on another thread (design 0059).
};

/// @brief What signal_watch takes for the widgets at or below an object (design 0151).
constexpr QLatin1StringView kVisibility("visibility");

/// @brief The active watches: an id each, and one watcher per watched overload.
struct Watches
{
    QPointer<EventSource> events; ///< The "signals" source; owns the watchers.
    std::shared_ptr<Sink> sink = std::make_shared<Sink>(); ///< Shared with the watchers.
    QMap<int, QList<SignalWatcher *>> active; ///< Watchers by watch id.
    QMap<int, QList<SignalWatcher *>> retired; ///< Ended, until their object goes; by id.
    /// @brief Made, not yet answered: their object's thread hasn't connected them, nor has
    ///        the time limit given up on it; by id.
    QMap<int, QList<SignalWatcher *>> pending;
    /// @brief The slot records of the watches with `slots` (design 0103), by id.
    QMap<int, std::shared_ptr<SlotRecording::WatchSlots>> slotRecords;
    /// @brief The slot records of pending watches, by id: stopped too if the source goes
    ///        before they are answered.
    QMap<int, std::shared_ptr<SlotRecording::WatchSlots>> pendingSlots;
    /// @brief What the `visibility` watches (design 0151) watch, by id.
    QMap<int, QString> visibility;
    /// @brief Who tells them: the `windows` source, while it lives.
    QPointer<EventSource> windows;
    /// @brief The signals source has gone: a pending watch answered later records nothing.
    bool letGoOf = false;
    int nextId = 1; ///< Id of the next watch.

    /// @brief Lets every watcher go as the signals source is destroyed: disconnected, and no
    ///        longer the source's child, so it isn't deleted while another thread may be
    ///        emitting into it. Each goes when its object does (the watch's destroyed
    ///        handler), or with the process. A pending watch's watchers are left to whichever
    ///        of its object's thread and the time limit answers it, which may come after the
    ///        source: that one deletes them, or connects them.
    void letGo()
    {
        // Slots stop being recorded with the server: otherwise Qt's hooks stay installed,
        // and every emission in the process goes through them (the 1.17.0 review).
        letGoOf = true;
        for (const int id : visibility.keys())
            endVisibility(id);
        for (const auto *map : { &slotRecords, &pendingSlots }) {
            for (const std::shared_ptr<SlotRecording::WatchSlots> &s : *map)
                SlotRecording::stopWatch(*s);
        }
        slotRecords.clear();
        pendingSlots.clear();
        for (const QList<SignalWatcher *> &watchers : std::as_const(pending)) {
            for (SignalWatcher *w : watchers)
                w->setParent(nullptr);
        }
        for (const auto *map : { &active, &retired }) {
            for (const QList<SignalWatcher *> &watchers : *map) {
                for (SignalWatcher *w : watchers) {
                    w->disconnectSender();
                    w->setParent(nullptr);
                }
            }
        }
    }

    /// @brief Ends the `visibility` watch @p id. @return What it watched; empty if there is
    ///        none such.
    QString endVisibility(int id)
    {
        // What has happened is reported first.
        if (auto *watching = qobject_cast<Detail::VisibilityWatching *>(windows.data());
            watching && visibility.contains(id))
            watching->unwatch(id);
        const QString brief = visibility.take(id);
        return brief.isEmpty() ? brief : brief + QLatin1Char(' ') + kVisibility;
    }

    /// @brief The ids of every watch.
    QList<int> ids() const { return active.keys() + visibility.keys(); }

    /// @brief Ends watch @p id; @p senderGone if its object was destroyed.
    /// @return What it watched, or an empty string if there is no such watch.
    ///
    /// Each watcher is disconnected at once, so that no emission after the unwatch is
    /// recorded. While its object lives, the watcher is kept, retired: another thread may be
    /// emitting into it at this moment (a worker thread's object, or a worker emitting a
    /// main-thread object's signal), and Qt's disconnect doesn't wait for that. The watch's
    /// destroyed handler deletes it when the object goes; nothing can emit after that.
    QString remove(int id, bool senderGone = false)
    {
        const QList<SignalWatcher *> watchers = active.take(id);
        QStringList what;
        for (SignalWatcher *w : watchers) {
            what << w->what();
            if (senderGone) {
                w->deleteLater();
            } else {
                w->disconnectSender();
            }
        }
        if (!senderGone && !watchers.isEmpty())
            retired.insert(id, watchers);
        QString result = what.join(QStringLiteral(", "));
        if (const std::shared_ptr<SlotRecording::WatchSlots> s = slotRecords.take(id)) {
            SlotRecording::stopWatch(*s);
            if (!result.isEmpty())
                result += QStringLiteral("; ") + SlotRecording::watchCounts(*s);
        }
        return result;
    }
};

/// @brief Whether @p m is a copy moc made for a default argument.
bool isClone(const QMetaMethod &m)
{
    return (static_cast<unsigned int>(m.attributes())
            & static_cast<unsigned int>(QMetaMethod::Cloned))
            != 0;
}

/// @brief The signals of @p mo named @p name, or with exactly that signature if @p name contains '('.
///
/// By name, moc's clones are left out: for a signal with default arguments,
/// such as QAbstractButton::clicked(bool checked = false), moc adds clicked(),
/// which is emitted together with clicked(bool). Watching both would report
/// every emission twice.
QList<QMetaMethod> matchingSignals(const QMetaObject *mo, const QString &name)
{
    const bool bySignature = name.contains(QLatin1Char('('));
    const QByteArray wanted = bySignature
            ? QMetaObject::normalizedSignature(name.toLatin1().constData())
            : name.toLatin1();
    QList<QMetaMethod> found;
    for (int i = 0; i < mo->methodCount(); ++i) {
        const QMetaMethod m = mo->method(i);
        if (m.methodType() != QMetaMethod::Signal)
            continue;
        if (bySignature ? m.methodSignature() == wanted : (m.name() == wanted && !isClone(m))) {
            found << m;
        }
    }
    return found;
}

/// @brief The signal names of @p mo, for error messages.
QString signalNames(const QMetaObject *mo)
{
    QStringList names;
    for (int i = 0; i < mo->methodCount(); ++i) {
        const QMetaMethod m = mo->method(i);
        if (m.methodType() == QMetaMethod::Signal && !names.contains(QString::fromLatin1(m.name())))
            names << QString::fromLatin1(m.name());
    }
    return names.join(QStringLiteral(", "));
}

/// @brief Ends the watch @p id of @p watchers when their object is destroyed. Call it while
///        the object is certainly alive: on its thread, or this one for this thread's.
void endWithTheObject(const QObject *o, const std::shared_ptr<Watches> &watches, int id,
                      const QList<SignalWatcher *> &watchers, const QString &what)
{
    // Only the first watcher's connection does the work; the context object makes it go
    // away with the watcher.
    QObject::connect(
            o, &QObject::destroyed, watchers.constFirst(),
            [weak = std::weak_ptr<Watches>(watches), id, what, watchers] {
                const auto ws = weak.lock();
                if (!ws) {
                    // The source went first, and let them go (Watches::letGo()).
                    for (SignalWatcher *w : watchers)
                        w->deleteLater();
                    return;
                }
                // An ended watch's watchers were kept until now (Watches::remove()).
                for (SignalWatcher *w : ws->retired.take(id))
                    w->deleteLater();
                if (!ws->active.contains(id))
                    return;
                ws->remove(id, true);
                if (ws->events) {
                    ws->events->emitEvent(
                            LogLevel::Info,
                            QStringLiteral("%1 was destroyed; watch %2 ended").arg(what).arg(id),
                            QStringLiteral("destroyed"), { { QStringLiteral("watch"), id } });
                }
            });
}

/// @brief What signal_watch knows of the watch it starts, for finishing it on this thread.
struct NewWatch
{
    int id = 0; ///< The watch's id.
    QList<SignalWatcher *> watchers; ///< One per matching signal; connected or not.
    QString name; ///< The signal asked for.
    QString objectId; ///< idFor() of the object.
    QString brief; ///< describeBrief() of the object.
    QString what; ///< describe() of the object, for an error.
    bool slotsAsked = false; ///< `slots` was given.
    std::shared_ptr<SlotRecording::WatchSlots> slotRecords; ///< Its slot records, when made.
    QString slotsWhy; ///< Why not, when asked for and not made.
};

/// @brief Finishes @p call once the watchers of @p watch are connected (or failed to be):
///        registers the watch, and answers.
void finishWatch(const ToolCall &call, Server &server, const std::shared_ptr<Watches> &watches,
                 const NewWatch &watch)
{
    watches->pending.remove(watch.id);
    watches->pendingSlots.remove(watch.id);
    QList<SignalWatcher *> connected;
    QStringList signatures;
    for (SignalWatcher *w : watch.watchers) {
        if (!w->isConnected()) {
            delete w; // never connected: nothing can be inside it
            continue;
        }
        connected << w;
        signatures << w->signature();
    }
    if (connected.isEmpty()) {
        if (watch.slotRecords)
            SlotRecording::stopWatch(*watch.slotRecords);
        call.fail(QStringLiteral("Could not connect to '%1' of %2").arg(watch.name, watch.what));
        return;
    }
    watches->active.insert(watch.id, connected);
    QJsonObject slotsJson;
    QString slotsText;
    if (watch.slotRecords && watches->letGoOf) {
        SlotRecording::stopWatch(*watch.slotRecords); // stopped already: idempotent
    } else if (watch.slotRecords) {
        watches->slotRecords.insert(watch.id, watch.slotRecords);
        slotsJson = { { QStringLiteral("recorded"), true } };
        slotsText = QStringLiteral(" Slots: recorded, as events with 'delivery' and 'from'. %1")
                            .arg(SlotRecording::directGap());
    } else if (watch.slotsAsked) {
        slotsJson = { { QStringLiteral("recorded"), false },
                      { QStringLiteral("why"), watch.slotsWhy } };
        slotsText = QStringLiteral(" Slots: not recorded (%1).").arg(watch.slotsWhy);
    }
    const quint64 last = ServerPrivate::get(&server)->lastSequence();
    QJsonObject result{ { QStringLiteral("watch"), watch.id },
                        { QStringLiteral("object"), watch.objectId },
                        { QStringLiteral("signals"), QJsonArray::fromStringList(signatures) },
                        { QStringLiteral("lastSequence"), static_cast<qint64>(last) } };
    if (!slotsJson.isEmpty())
        result.insert(QStringLiteral("slots"), slotsJson);
    call.finish(ToolResult::structured(result).setMessage(
            QStringLiteral("Watch %1: %2 %3. Each emission becomes an event from source '%4'. "
                           "After acting, call event_wait with sources=['%4'] and "
                           "sinceSequence=%5 (or event_read) to see them.%6")
                    .arg(watch.id)
                    .arg(watch.brief, signatures.join(QStringLiteral(", ")), kSourceName)
                    .arg(last)
                    .arg(slotsText)));
}

/// @brief Who answers a watch of another thread's object: its thread, once it has
///        connected, or the time limit, if that thread never runs the request.
struct ConnectRace
{
    std::mutex mutex; ///< Held while connecting, and while giving up.
    bool connected = false; ///< The thread connected; it answers.
    bool gaveUp = false; ///< The limit ran out first; the thread must not connect.
};

/// @brief Starts recording the slots of @p watch's signals @p matches of @p o: here, on the
///        main thread, before its watchers are connected (design 0103, section 1).
void startSlots(NewWatch &watch, QObject *o, const QList<QMetaMethod> &matches,
                const std::shared_ptr<SignalSink> &sink)
{
    watch.slotRecords = SlotRecording::startWatch(watch.id, o, matches, sink, &watch.slotsWhy);
    for (SignalWatcher *w : std::as_const(watch.watchers))
        w->setSlots(watch.slotRecords);
}

/// @brief Makes an event of @p change, for the `visibility` watch @p id.
void recordVisibility(EventSource *events, int id, const Detail::VisibilityChange &change)
{
    const SignalCapture::Guard guard; // a trace doesn't record the event machinery's signals
    const QJsonObject data{ { QStringLiteral("watch"), id },
                            { QStringLiteral("object"), change.object },
                            { QStringLiteral("signal"), QString(kVisibility) },
                            { QStringLiteral("arguments"),
                              QJsonArray{ Detail::visibilityWord(change.what) } } };
    Detail::emitWithStack(events, LogLevel::Info, Detail::visibilityText(change), kVisibility, data,
                          change.stack, Detail::QtsFunction::Named);
}

/// @brief signal_watch of `visibility`: what at or below @p o, a widget or a window, is shown,
///        hidden or deleted (design 0151).
void watchVisibility(const ToolCall &call, Server &server, const std::shared_ptr<Watches> &watches,
                     EventSource *windows, QObject *o)
{
    const int id = watches->nextId++;
    const QString brief = describeBrief(o);
    watches->windows = windows;
    watches->visibility.insert(id, brief);
    qobject_cast<Detail::VisibilityWatching *>(windows)->watch(
            id, o, [events = watches->events, id](const Detail::VisibilityChange &change) {
                if (events)
                    recordVisibility(events, id, change);
            });
    // Queued: a widget says that it is destroyed before Qt says so of it to event filters.
    QObject::connect(
            o, &QObject::destroyed, watches->events,
            [weak = std::weak_ptr<Watches>(watches), id, brief] {
                const auto ws = weak.lock();
                if (!ws || ws->endVisibility(id).isEmpty() || !ws->events)
                    return;
                ws->events->emitEvent(
                        LogLevel::Info,
                        QStringLiteral("%1 was destroyed; watch %2 ended").arg(brief).arg(id),
                        QStringLiteral("destroyed"), { { QStringLiteral("watch"), id } });
            },
            Qt::QueuedConnection);
    const quint64 last = ServerPrivate::get(&server)->lastSequence();
    QJsonObject result{ { QStringLiteral("watch"), id },
                        { QStringLiteral("object"), idFor(o) },
                        { QStringLiteral("signals"), QJsonArray{ QString(kVisibility) } },
                        { QStringLiteral("lastSequence"), static_cast<qint64>(last) } };
    QString slotsText;
    if (call.arguments().value(QStringLiteral("slots")).toBool()) {
        const QString why = QStringLiteral("visibility isn't a signal, so it has none");
        result.insert(QStringLiteral("slots"),
                      QJsonObject{ { QStringLiteral("recorded"), false },
                                   { QStringLiteral("why"), why } });
        slotsText = QStringLiteral(" Slots: not recorded (%1).").arg(why);
    }
    call.finish(ToolResult::structured(result).setMessage(
            QStringLiteral("Watch %1: what is shown, hidden or deleted at or below %2, also what "
                           "is created later. Each becomes an event from source '%3', with the "
                           "code behind it. After acting, call event_wait with sources=['%3'] and "
                           "sinceSequence=%4 (or event_read) to see them.%5")
                    .arg(id)
                    .arg(brief, kSourceName)
                    .arg(last)
                    .arg(slotsText)));
}

/// @brief The source of @p server that can watch @p o's visibility, or nullptr.
EventSource *visibilitySource(const Server &server, const QObject *o)
{
    if (!threadOf(o).isEmpty())
        return nullptr;
    for (EventSource *source : server.eventSources()) {
        const auto *watching = qobject_cast<Detail::VisibilityWatching *>(source);
        if (watching && watching->canWatch(o))
            return source;
    }
    return nullptr;
}

/// @brief Fails @p call if @p thread, the watched object's, doesn't connect @p watch within the
///        server's limit.
void giveUpInTime(const ToolCall &call, const Server &server,
                  const std::shared_ptr<Watches> &watches, const NewWatch &watch,
                  const std::shared_ptr<ConnectRace> &race, const QString &thread)
{
    const std::chrono::milliseconds limit = server.limits().guiResponseTimeout;
    if (limit <= std::chrono::milliseconds::zero())
        return;
    QTimer::singleShot(limit, call.context(), [race, watches, watch, call, thread, limit] {
        {
            const std::scoped_lock lock(race->mutex);
            if (race->connected)
                return; // its thread answers
            race->gaveUp = true;
        }
        if (watch.slotRecords)
            SlotRecording::stopWatch(*watch.slotRecords);
        watches->pending.remove(watch.id);
        watches->pendingSlots.remove(watch.id);
        qDeleteAll(watch.watchers); // never connected
        const QString where = thread == QLatin1String("an unnamed thread")
                ? thread
                : QStringLiteral("thread ") + thread;
        call.fail(QStringLiteral("%1 lives on %2, which didn't run the request within %3 s: it "
                                 "may have no event loop (a QThread whose run() doesn't call "
                                 "exec()), or be busy.")
                          .arg(watch.brief, where)
                          .arg(static_cast<double>(limit.count()) / 1000.0, 0, 'f', 1));
    });
}

/// @brief The signal_watch tool. An object of another thread is connected on its thread.
void signalWatch(const ToolCall &call, Server &server, const std::shared_ptr<Watches> &watches)
{
    const QJsonObject args = call.arguments();
    if (!watches->events) {
        call.fail(QStringLiteral("The '%1' event source was removed").arg(kSourceName));
        return;
    }
    const auto found = find(args.value(QStringLiteral("object")).toString());
    if (!found) {
        call.fail(found.error().message);
        return;
    }
    QObject *o = *found;
    if (Detail::asStandIn(o)) {
        call.fail(Detail::hasNoSignals(o)); // design 0165
        return;
    }
    NewWatch watch;
    watch.name = args.value(QStringLiteral("signal")).toString();
    const QList<QMetaMethod> matches = matchingSignals(o->metaObject(), watch.name);
    // A signal of that name is watched as any other.
    EventSource *const windows =
            matches.isEmpty() && watch.name == kVisibility ? visibilitySource(server, o) : nullptr;
    if (matches.isEmpty() && !windows) {
        call.fail(QStringLiteral("%1 has no signal '%2'. Its signals: %3")
                          .arg(describe(o), watch.name, signalNames(o->metaObject())));
        return;
    }
    if (watches->ids().size() >= kMaxWatches) {
        call.fail(QStringLiteral("Too many watches (limit %1); end some with signal_unwatch")
                          .arg(kMaxWatches));
        return;
    }
    if (windows) {
        watchVisibility(call, server, watches, windows, o);
        return;
    }
    watch.id = watches->nextId++;
    watch.objectId = idFor(o);
    watch.brief = describeBrief(o);
    watch.what = describe(o);
    for (const QMetaMethod &m : matches)
        watch.watchers << new SignalWatcher(watch.id, o, m, watches->events, watches->sink);
    watch.slotsAsked = args.value(QStringLiteral("slots")).toBool();
    if (watch.slotsAsked)
        startSlots(watch, o, matches, watches->sink);

    const QString thread = threadOf(o);
    if (thread.isEmpty()) {
        for (SignalWatcher *w : std::as_const(watch.watchers))
            w->connectTo(o);
        endWithTheObject(o, watches, watch.id, watch.watchers, watch.brief);
        finishWatch(call, server, watches, watch);
        return;
    }

    // Another thread's: connected there, where its signals are emitted, then answered here.
    watches->pending.insert(watch.id, watch.watchers);
    if (watch.slotRecords)
        watches->pendingSlots.insert(watch.id, watch.slotRecords);
    const auto race = std::make_shared<ConnectRace>();
    QObject *home = watch.watchers.constFirst();
    auto connectThere = [guard = QPointer<QObject>(o), race, watches, watch, home, call, &server] {
        QObject *sender = guard.data(); // on its own thread: it can't go meanwhile
        if (!sender)
            return;
        {
            const std::scoped_lock lock(race->mutex);
            if (race->gaveUp)
                return;
            for (SignalWatcher *w : watch.watchers)
                w->connectTo(sender);
            endWithTheObject(sender, watches, watch.id, watch.watchers, watch.brief);
            race->connected = true;
        }
        QMetaObject::invokeMethod(
                home,
                [call, &server, watches, watch] { finishWatch(call, server, watches, watch); },
                Qt::QueuedConnection);
    };
    if (const auto port = Detail::portForThread(o->thread())) {
        // A thread without an event loop that pumps a port (design 0062).
        port->post({ std::move(connectThere), { } });
    } else {
        QMetaObject::invokeMethod(o, std::move(connectThere), Qt::QueuedConnection);
    }
    giveUpInTime(call, server, watches, watch, race, thread);
}

/// @brief The signal_unwatch tool.
/// @brief A watch ended by signal_unwatch: what it watched, and with `slots`, what to read
///        to name the deliveries it didn't see (design 0126).
struct EndedWatch
{
    int id = 0; ///< Its id.
    QString what; ///< What remove() said; empty if there was no such watch.
    std::shared_ptr<SlotRecording::WatchSlots> records; ///< With `slots`.
    QPointer<QObject> sender; ///< The watched object.
    QPointer<QThread> thread; ///< Its thread, as it was when the watch began.
};

/// @brief Ends watch @p id of @p watches.
EndedWatch endWatch(Watches &watches, int id)
{
    EndedWatch ended{ id, { }, watches.slotRecords.value(id), { }, { } };
    if (watches.visibility.contains(id)) {
        ended.what = watches.endVisibility(id);
        return ended;
    }
    if (const QList<SignalWatcher *> watchers = watches.active.value(id); !watchers.isEmpty()) {
        ended.sender = watchers.constFirst()->watched();
        ended.thread = watchers.constFirst()->watchedThread();
    }
    ended.what = watches.remove(id);
    return ended;
}

/// @brief Names what each of @p ended didn't see, then calls @p done with the note's lines
///        for each, in order.
void nameAll(const QList<EndedWatch> &ended, QObject *context, std::chrono::milliseconds limit,
             std::function<void(const QList<QStringList> &)> done)
{
    struct State
    {
        QList<QStringList> lines; ///< By watch.
        qsizetype pending = 0; ///< Not answered yet.
        std::function<void(const QList<QStringList> &)> done; ///< Called once.
    };
    const auto state = std::make_shared<State>();
    state->lines.resize(ended.size());
    state->done = std::move(done);
    for (const EndedWatch &e : ended) {
        if (e.records && !e.what.isEmpty())
            ++state->pending;
    }
    if (state->pending == 0) {
        state->done(state->lines);
        return;
    }
    for (qsizetype i = 0; i < ended.size(); ++i) {
        const EndedWatch &e = ended.at(i);
        if (!e.records || e.what.isEmpty())
            continue;
        SlotRecording::nameUnseen(*e.records, e.sender, e.thread, context, limit,
                                  [state, i](const QStringList &lines) {
                                      state->lines.replace(i, lines);
                                      if (--state->pending == 0)
                                          state->done(state->lines);
                                  });
    }
}

/// @brief The signal_unwatch tool. With `slots`, answered once the connections of the
///        watched object are read, on its thread (design 0126).
void signalUnwatch(const ToolCall &call, const std::shared_ptr<Watches> &watches,
                   std::chrono::milliseconds limit)
{
    const QJsonObject args = call.arguments();
    if (args.value(QStringLiteral("all")).toBool()) {
        const QList<int> ids = watches->ids();
        QList<EndedWatch> ended;
        for (const int id : ids)
            ended << endWatch(*watches, id);
        nameAll(ended, call.context(), limit, [call, ended](const QList<QStringList> &lines) {
            QStringList withSlots; // their slot counts would be lost otherwise
            QStringList notes;
            for (qsizetype i = 0; i < ended.size(); ++i) {
                if (!ended.at(i).records)
                    continue;
                withSlots << QStringLiteral("watch %1 (%2)")
                                     .arg(ended.at(i).id)
                                     .arg(ended.at(i).what);
                notes << lines.at(i);
            }
            QString text = QStringLiteral("Ended %1 watch(es)%2")
                                   .arg(ended.size())
                                   .arg(withSlots.isEmpty() ? QString()
                                                            : QStringLiteral(": ")
                                                        + withSlots.join(QStringLiteral("; ")));
            if (!notes.isEmpty())
                text += QLatin1Char('\n') + notes.join(QLatin1Char('\n'));
            call.finish(ToolResult::text(text));
        });
        return;
    }
    if (!args.contains(QStringLiteral("watch"))) {
        call.finish(ToolResult::error(
                QStringLiteral("Give 'watch' (an id from signal_watch) or 'all': true")));
        return;
    }
    const double requested = args.value(QStringLiteral("watch")).toDouble();
    const int id = requested >= 1 && requested <= watches->nextId ? static_cast<int>(requested) : 0;
    const EndedWatch ended = endWatch(*watches, id);
    if (ended.what.isEmpty()) {
        QStringList ids;
        for (const int active : watches->ids())
            ids << QString::number(active);
        call.finish(
                ToolResult::error(QStringLiteral("No watch %1. Active watches: %2")
                                          .arg(requested)
                                          .arg(ids.isEmpty() ? QStringLiteral("none")
                                                             : ids.join(QStringLiteral(", ")))));
        return;
    }
    nameAll({ ended }, call.context(), limit, [call, ended](const QList<QStringList> &lines) {
        QString text = QStringLiteral("Ended watch %1 (%2)").arg(ended.id).arg(ended.what);
        if (!lines.constFirst().isEmpty())
            text += QLatin1Char('\n') + lines.constFirst().join(QLatin1Char('\n'));
        call.finish(ToolResult::text(text));
    });
}

} // namespace

void installSignalTools(Server &server)
{
    if (server.hasTool(QStringLiteral("signal_watch")))
        return; // already installed (installStandardTools may be called more than once)
    // Only for the profiles that list its tools (design 0081).
    ServerPrivate::get(&server)->appendInstructions(
            QStringLiteral("signal_watch and signal_trace_start record emissions as events "
                           "from 'signals'; signal_trace_stop sums a trace up."),
            ToolProfile::Observe);
    const auto watches = std::make_shared<Watches>();
    auto *events = new SignalsSource(watches->sink);
    server.addEventSource(events);
    watches->events = events;
    // Before the source deletes its children (destroyed() comes first in ~QObject). Held,
    // not weak: in ~Server the tools, and the last other hold on the watches, go first.
    QObject::connect(events, &QObject::destroyed, [watches] { watches->letGo(); });

    ToolDefinition watch;
    watch.name = QStringLiteral("signal_watch");
    watch.profile = ToolProfile::Observe;
    watch.title = QStringLiteral("Watch a signal");
    watch.description = QStringLiteral(
            "Record a signal's emissions, with arguments, as events from 'signals'.");
    watch.inputSchema = Schema::object(
            {
                    { QStringLiteral("object"),
                      Schema::property(JsonType::String, QStringLiteral("Object spec.")) },
                    { QStringLiteral("signal"),
                      Schema::property(JsonType::String,
                                       QStringLiteral("Signal; or visibility: widgets in it shown, "
                                                      "hidden, deleted.")) },
                    { QStringLiteral("slots"), slotsProperty() },
            },
            { QStringLiteral("object"), QStringLiteral("signal") });
    server.addAsyncTool(watch, [&server, watches](const ToolCall &call) {
        signalWatch(call, server, watches);
    });

    ToolDefinition unwatch;
    unwatch.name = QStringLiteral("signal_unwatch");
    unwatch.profile = ToolProfile::Observe;
    unwatch.title = QStringLiteral("Stop watching a signal");
    unwatch.description = QStringLiteral("End a watch, or all.");
    unwatch.inputSchema = Schema::object({
            { QStringLiteral("watch"),
              Schema::property(JsonType::Integer, QStringLiteral("From signal_watch.")) },
            { QStringLiteral("all"),
              Schema::property(JsonType::Boolean, QStringLiteral("End every watch.")) },
    });
    server.addAsyncTool(unwatch, [&server, watches](const ToolCall &call) {
        signalUnwatch(call, watches, server.limits().guiResponseTimeout);
    });

    // Once, as the server is set up, and never taken away (design 0103, decision 3).
    SlotRecording::registerEventNotify();
    installSignalTraceTools(server, events, watches->sink);
}

} // namespace Sonde
