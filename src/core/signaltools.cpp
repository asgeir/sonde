/// @file signaltools.cpp
/// @brief The signal_watch / signal_unwatch tools: signal emissions as events.
///        Also the argument capture they share with signal_trace_start (signaltrace.cpp).

#include "eventsource_p.h"
#include "objectspec_p.h"
#include "server_p.h"
#include "signalcapture_p.h"
#include "threadport_p.h"
#include "valuebudget_p.h"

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

/// @brief Where the watchers' events go, for as long as the "signals" source lives.
///
/// Shared by the source and its watchers, which can outlive it (Watches::letGo()).
/// A watcher of another thread's object emits on that thread, so the source can be
/// destroyed during an emission: the mutex makes its destructor wait for that one.
struct Sink
{
    std::mutex mutex; ///< Held while emitting, and while the source lets go.
    EventSource *events = nullptr; ///< The source; nullptr once it is being destroyed.
};

/// @brief The schema of the events' data, for each of its categories: an emission of a
///        watched signal (the signal's name), "destroyed", "trace" and "trace_end"
///        (signaltrace.cpp).
QJsonObject signalsDataSchema()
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
                         QStringLiteral("More were emitted than its share of events.")) } },
            { QStringLiteral("object"), QStringLiteral("description"), QStringLiteral("signal"),
              QStringLiteral("count"), QStringLiteral("first"), QStringLiteral("last"),
              QStringLiteral("recorded"), QStringLiteral("capped") });
    return Detail::closedObject(
            {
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
                      property(JsonType::String,
                               QStringLiteral("Id of the object that emitted.")) },
                    { QStringLiteral("signal"),
                      property(JsonType::String, QStringLiteral("The signal's signature.")) },
                    { QStringLiteral("arguments"),
                      Schema::arrayProperty({ }, QStringLiteral("Its arguments, as JSON.")) },
                    { QStringLiteral("reason"),
                      property(JsonType::String,
                               QStringLiteral("\"trace_end\": why the trace ended.")) },
                    { QStringLiteral("emissions"),
                      property(JsonType::Integer,
                               QStringLiteral("\"trace_end\": emissions counted.")) },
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
                      Schema::arrayProperty(
                              property(JsonType::String, { }),
                              QStringLiteral("\"trace_end\": objects destroyed during it.")) },
            },
            { },
            QStringLiteral("By category: a watched signal's name (watch, object, signal, "
                           "arguments), \"destroyed\" (watch), \"trace\" (trace, emission, "
                           "object, signal, arguments), \"trace_end\" (the trace's summary)."));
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
          m_sink(std::move(sink)),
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
        return static_cast<bool>(m_connection);
    }
    Q_DISABLE_COPY_MOVE(SignalWatcher)
    ~SignalWatcher() override = default;

    /// @brief Whether the connection was made.
    bool isConnected() const { return static_cast<bool>(m_connection); }
    /// @brief Stops new emissions reaching this watcher, at once and from any thread.
    ///
    /// Through the connection's handle, so the sender is never touched: on another thread
    /// it may be being destroyed at this moment. Qt orders the two.
    void disconnectSender() { QObject::disconnect(m_connection); }
    /// @brief The watched signal's signature, e.g. "clicked(bool)".
    QString signature() const { return QString::fromLatin1(m_signal.methodSignature()); }
    /// @brief What is watched, e.g. "@0x.. QPushButton#ok clicked(bool)".
    QString what() const { return m_sender + QLatin1Char(' ') + signature(); }

    /// @brief Handles the slot this watcher was connected to; everything else goes to QObject.
    int qt_metacall(QMetaObject::Call call, int id, void **argv) override
    {
        id = QObject::qt_metacall(call, id, argv);
        if (id < 0)
            return id;
        if (call == QMetaObject::InvokeMetaMethod) {
            if (id == 0)
                record(argv);
            --id;
        }
        return id;
    }

private:
    /// @brief Emits one event for an emission whose arguments are argv[1..n].
    void record(void **argv)
    {
        // Watching the event machinery's own signals would otherwise recurse.
        const SignalCapture::Guard guard;
        if (!guard.active())
            return;
        const QVariantList args = SignalCapture::arguments(m_signal, argv);
        if (m_otherThread || QThread::currentThread() == thread()) {
            emitRecorded(args);
        } else {
            // Emitted from another thread (the object lives here, but a worker emitted the signal):
            // describe it and emit the event on this thread, where the tree may be touched.
            QMetaObject::invokeMethod(
                    this, [this, args] { emitRecorded(args); }, Qt::QueuedConnection);
        }
    }

    /// @brief Emits the event for one emission whose arguments record() captured.
    void emitRecorded(const QVariantList &args)
    {
        const SignalCapture::Guard guard;
        QStringList texts;
        const QJsonArray values = SignalCapture::toJson(args, &texts);
        const QString name = QString::fromLatin1(m_signal.name());
        const std::scoped_lock lock(m_sink->mutex);
        if (!m_sink->events)
            return; // the source has gone (a queued emission, say)
        m_sink->events->emitEvent(
                LogLevel::Info,
                QStringLiteral("%1 %2(%3)").arg(m_sender, name, texts.join(QStringLiteral(", "))),
                name,
                { { QStringLiteral("watch"), m_watch },
                  { QStringLiteral("object"), m_senderId },
                  { QStringLiteral("signal"), signature() },
                  { QStringLiteral("arguments"), values } });
    }

    int m_watch; ///< Watch id.
    QMetaMethod m_signal; ///< The watched signal.
    std::shared_ptr<Sink> m_sink; ///< Where emissions go: the source, while it lives.
    QString m_sender; ///< describeBrief() of the sender, taken when the watch started.
    QString m_senderId; ///< idFor() of the sender.
    QMetaObject::Connection m_connection; ///< To the watched signal; false if it failed.
    bool m_otherThread = false; ///< The sender lives on another thread (design 0059).
};

/// @brief The active watches: an id each, and one watcher per watched overload.
struct Watches
{
    QPointer<EventSource> events; ///< The "signals" source; owns the watchers.
    std::shared_ptr<Sink> sink = std::make_shared<Sink>(); ///< Shared with the watchers.
    QMap<int, QList<SignalWatcher *>> active; ///< Watchers by watch id.
    QMap<int, QList<SignalWatcher *>> retired; ///< Ended, until their object goes; by id.
    int nextId = 1; ///< Id of the next watch.

    /// @brief Lets every watcher go as the signals source is destroyed: disconnected, and no
    ///        longer the source's child, so it isn't deleted while another thread may be
    ///        emitting into it. Each goes when its object does (the watch's destroyed
    ///        handler), or with the process.
    void letGo()
    {
        for (const auto *map : { &active, &retired }) {
            for (const QList<SignalWatcher *> &watchers : *map) {
                for (SignalWatcher *w : watchers) {
                    w->disconnectSender();
                    w->setParent(nullptr);
                }
            }
        }
    }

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
        return what.join(QStringLiteral(", "));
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
};

/// @brief Finishes @p call once the watchers of @p watch are connected (or failed to be):
///        registers the watch, and answers.
void finishWatch(const ToolCall &call, Server &server, const std::shared_ptr<Watches> &watches,
                 const NewWatch &watch)
{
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
        call.fail(QStringLiteral("Could not connect to '%1' of %2").arg(watch.name, watch.what));
        return;
    }
    watches->active.insert(watch.id, connected);
    const quint64 last = ServerPrivate::get(&server)->lastSequence();
    const QJsonObject result{ { QStringLiteral("watch"), watch.id },
                              { QStringLiteral("object"), watch.objectId },
                              { QStringLiteral("signals"), QJsonArray::fromStringList(signatures) },
                              { QStringLiteral("lastSequence"), static_cast<qint64>(last) } };
    call.finish(ToolResult::structured(result).setMessage(
            QStringLiteral("Watch %1: %2 %3. Each emission becomes an event from source '%4'. "
                           "After acting, call event_wait with sources=['%4'] and "
                           "sinceSequence=%5 (or event_read) to see them.")
                    .arg(watch.id)
                    .arg(watch.brief, signatures.join(QStringLiteral(", ")), kSourceName)
                    .arg(last)));
}

/// @brief Who answers a watch of another thread's object: its thread, once it has
///        connected, or the time limit, if that thread never runs the request.
struct ConnectRace
{
    std::mutex mutex; ///< Held while connecting, and while giving up.
    bool connected = false; ///< The thread connected; it answers.
    bool gaveUp = false; ///< The limit ran out first; the thread must not connect.
};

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
    NewWatch watch;
    watch.name = args.value(QStringLiteral("signal")).toString();
    const QList<QMetaMethod> matches = matchingSignals(o->metaObject(), watch.name);
    if (matches.isEmpty()) {
        call.fail(QStringLiteral("%1 has no signal '%2'. Its signals: %3")
                          .arg(describe(o), watch.name, signalNames(o->metaObject())));
        return;
    }
    if (watches->active.size() >= kMaxWatches) {
        call.fail(QStringLiteral("Too many watches (limit %1); end some with signal_unwatch")
                          .arg(kMaxWatches));
        return;
    }
    watch.id = watches->nextId++;
    watch.objectId = idFor(o);
    watch.brief = describeBrief(o);
    watch.what = describe(o);
    for (const QMetaMethod &m : matches)
        watch.watchers << new SignalWatcher(watch.id, o, m, watches->events, watches->sink);

    const QString thread = threadOf(o);
    if (thread.isEmpty()) {
        for (SignalWatcher *w : std::as_const(watch.watchers))
            w->connectTo(o);
        endWithTheObject(o, watches, watch.id, watch.watchers, watch.brief);
        finishWatch(call, server, watches, watch);
        return;
    }

    // Another thread's: connected there, where its signals are emitted, then answered here.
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
    const std::chrono::milliseconds limit = server.limits().guiResponseTimeout;
    if (limit <= std::chrono::milliseconds::zero())
        return;
    QTimer::singleShot(limit, call.context(), [race, watch, call, thread, limit] {
        {
            const std::scoped_lock lock(race->mutex);
            if (race->connected)
                return; // its thread answers
            race->gaveUp = true;
        }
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

/// @brief The signal_unwatch tool.
ToolResult signalUnwatch(const std::shared_ptr<Watches> &watches, const QJsonObject &args)
{
    if (args.value(QStringLiteral("all")).toBool()) {
        const QList<int> ids = watches->active.keys();
        for (const int id : ids)
            watches->remove(id);
        return ToolResult::text(QStringLiteral("Ended %1 watch(es)").arg(ids.size()));
    }
    if (!args.contains(QStringLiteral("watch"))) {
        return ToolResult::error(
                QStringLiteral("Give 'watch' (an id from signal_watch) or 'all': true"));
    }
    const double requested = args.value(QStringLiteral("watch")).toDouble();
    const int id = requested >= 1 && requested <= watches->nextId ? static_cast<int>(requested) : 0;
    const QString what = watches->remove(id);
    if (what.isEmpty()) {
        QStringList ids;
        for (const int active : watches->active.keys())
            ids << QString::number(active);
        return ToolResult::error(QStringLiteral("No watch %1. Active watches: %2")
                                         .arg(requested)
                                         .arg(ids.isEmpty() ? QStringLiteral("none")
                                                            : ids.join(QStringLiteral(", "))));
    }
    return ToolResult::text(QStringLiteral("Ended watch %1 (%2)").arg(id).arg(what));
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
            "Record each emission of one signal as an event (source 'signals'), with its "
            "arguments, e.g. to check that a click emits clicked().");
    watch.inputSchema = Schema::object(
            {
                    { QStringLiteral("object"),
                      Schema::property(JsonType::String, QStringLiteral("Object spec.")) },
                    { QStringLiteral("signal"),
                      Schema::property(JsonType::String, QStringLiteral("Signal name.")) },
            },
            { QStringLiteral("object"), QStringLiteral("signal") });
    server.addAsyncTool(watch, [&server, watches](const ToolCall &call) {
        signalWatch(call, server, watches);
    });

    ToolDefinition unwatch;
    unwatch.name = QStringLiteral("signal_unwatch");
    unwatch.profile = ToolProfile::Observe;
    unwatch.title = QStringLiteral("Stop watching a signal");
    unwatch.description = QStringLiteral("End a watch started with signal_watch, or all of them.");
    unwatch.inputSchema = Schema::object({
            { QStringLiteral("watch"),
              Schema::property(JsonType::Integer, QStringLiteral("Watch id from signal_watch.")) },
            { QStringLiteral("all"),
              Schema::property(JsonType::Boolean, QStringLiteral("End every watch.")) },
    });
    server.addTool(unwatch,
                   [watches](const QJsonObject &args) { return signalUnwatch(watches, args); });

    installSignalTraceTools(server, events);
}

} // namespace Sonde
