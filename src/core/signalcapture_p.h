#pragma once

/// @file signalcapture_p.h
/// @brief Shared by signal_watch and signal_trace_start: capturing a signal's
///        arguments, and installing the trace tools.

#include <sonde/sonde_core_export.h>

#include <QtCore/QJsonArray>
#include <QtCore/QMetaMethod>
#include <QtCore/QPointer>
#include <QtCore/QStringList>
#include <QtCore/QThread>
#include <QtCore/QVariantList>

#include <chrono>
#include <functional>
#include <memory>
#include <mutex>

QT_BEGIN_NAMESPACE
class QObject;
QT_END_NAMESPACE

namespace Sonde {

class EventSource;
class Server;

/// @brief Where the "signals" events go, for as long as the source lives.
///
/// Shared by the source, the watchers and the traces' slot records, which can outlive it.
/// They emit on any thread, so the source can be destroyed during an emission: the mutex
/// makes its destructor wait for that one.
struct SignalSink
{
    std::mutex mutex; ///< Held while emitting, and while the source lets go.
    EventSource *events = nullptr; ///< The source; nullptr once it is being destroyed.
};

/// @brief Capturing the arguments of a signal emission.
namespace SignalCapture {

/// @brief Copies the arguments of an emission of @p signal, which are argv[1..n].
///
/// Called on the emitting thread, while the arguments are valid. QObject
/// pointers are kept as QPointer<QObject>: by the time they are described, on
/// the main thread, the object may be gone. destroyed(QObject*)'s argument, the
/// object whose destructor is running, is kept as its id only.
QVariantList arguments(const QMetaMethod &signal, void *const *argv);

/// @brief Converts what arguments() captured to JSON; @p texts receives each one as text.
QJsonArray toJson(const QVariantList &args, QStringList *texts);

/// @brief Set while this thread records an emission, so the signals that
///        recording emits (the event machinery's own) aren't recorded in turn.
bool &recording();

/// @brief Sets recording() for its lifetime, if it wasn't set already.
class Guard
{
public:
    /// @brief Takes the flag; check active() before recording.
    Guard() : m_active(!recording()) { recording() = true; }
    /// @brief Gives the flag back, if this guard took it.
    ~Guard()
    {
        if (m_active)
            recording() = false;
    }
    Q_DISABLE_COPY_MOVE(Guard)

    /// @brief Whether this guard took the flag (false: already recording, so don't).
    bool active() const { return m_active; }

private:
    bool m_active; ///< Whether this guard set the flag.
};

} // namespace SignalCapture

/// @brief Registers signal_trace_start and signal_trace_stop, which report to @p events,
///        and from other threads through @p sink. Called by installSignalTools().
void installSignalTraceTools(Server &server, EventSource *events,
                             const std::shared_ptr<SignalSink> &sink);

/// @brief The `slots` property of signal_trace_start and signal_watch (design 0103).
QJsonObject slotsProperty();

/// @brief The slots a signal ran, for signal_watch (design 0103). The traces' side is in
///        signaltrace.cpp, which shares Qt's callbacks with it.
namespace SlotRecording {

class WatchSlots;

/// @brief Starts recording the slots @p signalList of @p sender run, for watch @p watch,
///        reporting through @p sink. Main thread. @return The recording, or nullptr with
///        @p why set when it can't be made.
std::shared_ptr<WatchSlots> startWatch(int watch, QObject *sender,
                                       const QList<QMetaMethod> &signalList,
                                       const std::shared_ptr<SignalSink> &sink, QString *why);
/// @brief Stops @p slots recording (once). Main thread.
void stopWatch(WatchSlots &records);
/// @brief Names what the deliveries @p records didn't see could have been (design 0126):
///        reads the connections of @p sender, the watched object, on @p thread, its thread as
///        recorded when the watch began, and calls
///        @p done here with the note's lines, empty if there is nothing to name. Main thread,
///        after stopWatch(); dropped if @p context goes first.
void nameUnseen(const WatchSlots &records, const QPointer<QObject> &sender,
                const QPointer<QThread> &thread, QObject *context, std::chrono::milliseconds limit,
                std::function<void(const QStringList &)> done);
/// @brief What @p slots recorded, for signal_unwatch's reply.
QString watchCounts(const WatchSlots &records);
/// @brief The number of the emission of @p signalIndex of @p sender under way on this thread,
///        as @p slots numbered it, and the one it happened inside; {0, 0} if none.
std::pair<qint64, qint64> watchEmission(const WatchSlots &records, const QObject *sender,
                                        int signalIndex);
/// @brief Notes that Sonde connected (@p delta 1) or disconnected (-1) one of its own
///        objects to @p signalIndex of @p sender, which the count of connections leaves out.
void ownConnection(const QObject *sender, int signalIndex, int delta);
/// @brief Notes that @p receiver, one of Sonde's objects, gained (@p delta 1) or lost (-1)
///        a connection to an object of the application (design 0125).
void ownReceiver(const QObject *receiver, int delta);
/// @brief Whether @p receiver is one of Sonde's, connected to an object of the application.
///        Compares addresses only, so any thread.
bool isOwnReceiver(const QObject *receiver);
/// @brief @p signal's index among all the signals of its class, as Qt's callbacks give it.
int signalIndexOf(const QMetaMethod &signal);
/// @brief What a trace or watch with slots can't see (design 0103, section 8), as it says it.
QString directGap();
/// @brief Tests only: makes the check of QMetaCallEvent's layout report @p problem, as if it
///        had failed; an empty one checks again.
SONDE_CORE_EXPORT void forceLayoutProblemForTest(const QString &problem);
/// @brief Tests only: makes the layout check report that it can't read a slot object's
///        member-function pointer (design 0113) when @p problem, as if it had failed.
SONDE_CORE_EXPORT void forceMemberSlotProblemForTest(bool problem);
/// @brief The name of slot object @p slotObject's function, as traces name it (design 0113);
///        a member-function pointer's own name only if @p memberReadable.
QJsonValue slotObjectFunction(const void *slotObject, bool memberReadable);
/// @brief Whether @p receiver's method @p methodIndex is one of Sonde's own (a trace's
///        handler, a watch's watcher). On @p receiver's thread.
bool isSondesReceiver(const QObject *receiver, int methodIndex);
/// @brief QObject::receivers() of @p signal of @p sender: its connections, QML's handlers
///        included.
int connectionCount(const QObject *sender, const QMetaMethod &signal);
/// @brief Registers the event-notify callback (design 0103, decision 3), once.
void registerEventNotify();
/// @brief Whether the event-notify callback was registered as Sonde's library loaded, because
///        `SONDE_LOCAL` or `SONDE_HTTP` was set (design 0120).
SONDE_CORE_EXPORT bool registeredAtLoad();

} // namespace SlotRecording

} // namespace Sonde
