#pragma once

/// @file threadport_p.h
/// @brief Private: the state behind ThreadPort and Snapshot, and how Sonde reaches them
///        (design 0062).

#include <sonde/threadport.h>

#include <QtCore/QObject>
#include <QtCore/QVariant>

#include <atomic>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <optional>
#include <vector>

QT_BEGIN_NAMESPACE
class QThread;
QT_END_NAMESPACE

namespace Sonde::Detail {

/// @brief A ThreadPort's state, shared with Sonde. The thread's own calls (pump(),
///        addObject()) and Sonde's (post(), the values) meet under mutex.
class PortState : public std::enable_shared_from_this<PortState>
{
public:
    /// @brief One request: what to run on the thread, and what to do if it never runs (the
    ///        port ended first). Either runs, once.
    struct Request
    {
        std::function<void()> run; ///< On the thread, inside pump().
        std::function<void()> dropped; ///< Wherever the port ends; may be empty.
    };

    /// @brief Queues @p request and wakes the thread. From any thread. @return false if the
    ///        port has ended (then @p request is dropped, and its dropped() not called).
    bool post(Request &&request);
    /// @brief Runs what has come in (ThreadPort::pump()).
    void pump();
    /// @brief Ends it: drops what is waiting (ThreadPort's destructor).
    void end();

    /// @brief Reads object @p index now, on the thread, into its cached values. Thread only.
    void readObject(std::size_t index);
    /// @brief The cached values of object @p index: as of the last read. Any thread.
    Values cachedValues(std::size_t index);
    /// @brief Queues a read of every object, unless one is queued. Any thread.
    void refreshSoon();

    std::string name; ///< The port's name.
    /// @brief The thread that made it, as Qt knows it. Looked up only once a
    ///        QCoreApplication exists (design 0068): asking Qt sooner, on a thread of a
    ///        process without Qt, would make that thread Qt's main one. Until then, null.
    std::atomic<QThread *> thread{ nullptr };
    /// @brief Looks up thread, if it isn't yet and Qt has started. On the port's thread.
    void findThread();
    std::atomic<int> pending{ 0 }; ///< Requests queued: pump()'s quick check.

    std::mutex mutex; ///< Guards what follows.
    bool ended = false; ///< The port has ended.
    std::deque<Request> queue; ///< Waiting requests.
    std::function<void()> wake; ///< setWake().
    /// @brief Calls of wake running now, outside the lock. end() and setWake() wait for
    ///        them, so a wake never runs after what it captured is gone.
    int wakesRunning = 0;
    std::condition_variable wakeDone; ///< wakesRunning went down.
    /// @brief Waits, with @p lock on mutex, until no call of wake is running.
    void waitForWakes(std::unique_lock<std::mutex> &lock);
    std::vector<PortObject> objects; ///< addObject(), in order.
    std::vector<Values> cache; ///< Each object's values, as last read.
    bool refreshQueued = false; ///< A refreshSoon() read is waiting.
};

/// @brief A Snapshot's state, shared with Sonde.
class SnapshotState
{
public:
    std::string name; ///< Its name.
    std::string className; ///< Its class.
    std::mutex mutex; ///< Guards what follows. The publisher only ever try_locks it.
    Values values; ///< The last values published.
    std::int64_t publishedMs = -1; ///< When, on a steady clock; -1 before the first.
};

/// @brief The live port of thread @p thread, or none. Any thread.
std::shared_ptr<PortState> portForThread(const QThread *thread);

/// @brief The port, and index of the object, that stand-in @p object shows; or none.
///        Main thread.
std::optional<std::pair<std::shared_ptr<PortState>, std::size_t>>
portObjectOf(const QObject *object);

/// @brief For a stand-in of a port, or of one of its objects: the port. For a snapshot's:
///        nullptr, with @p isSnapshot set. Otherwise nullptr. Main thread.
std::shared_ptr<PortState> portOfStandIn(const QObject *object, bool *isSnapshot);

/// @brief The live snapshot called @p name, or none: for tests, which hold its lock as a
///        reader does.
SONDE_CORE_EXPORT std::shared_ptr<SnapshotState> snapshotNamed(const std::string &name);
/// @brief The live port called @p name, or none: for tests, which wait for a request to
///        reach it.
SONDE_CORE_EXPORT std::shared_ptr<PortState> portNamed(const std::string &name);

/// @brief Makes ports and snapshots show in the object tree (once). Main thread.
SONDE_CORE_EXPORT void installThreadPortTree();

/// @brief @p value as a QVariant.
QVariant toVariant(const Value &value);
/// @brief @p variant as a Value, if it is a bool, a number or a string.
std::optional<Value> fromVariant(const QVariant &variant);
/// @brief @p values as a QVariantMap.
QVariantMap toVariantMap(const Values &values);

} // namespace Sonde::Detail
