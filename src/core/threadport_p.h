#pragma once

/// @file threadport_p.h
/// @brief Private: the state behind ThreadPort and Snapshot, and how Sonde reaches them
///        (design 0062).

#include <sonde/threadport.h>

#include <QtCore/QObject>
#include <QtCore/QPointer>
#include <QtCore/QStringList>
#include <QtCore/QVariant>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

QT_BEGIN_NAMESPACE
class QThread;
QT_END_NAMESPACE

namespace Sonde {
class Server;
class ToolCall;
} // namespace Sonde

namespace Sonde::Detail {

class PortRequestState;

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
    /// @brief On the port's thread, inside a request's run: starts @p request
    ///        (PortRequestState::start()), and notes it as what the port is running until
    ///        that run returns (design 0174). @return false: it was given up, and must not
    ///        run.
    bool begin(const std::shared_ptr<PortRequestState> &request);
    /// @brief The request begin() noted, if one is running now. Any thread.
    std::shared_ptr<const PortRequestState> running();
    /// @brief Ends it: drops what is waiting (ThreadPort's destructor).
    void end();

    /// @brief An object as the tree shows it: what a walk copies, without its functions.
    struct Shown
    {
        quintptr key = 0; ///< Its stand-in's key.
        std::string className; ///< Its class.
        std::string name; ///< Its name.
    };

    /// @brief Adds @p object (ThreadPort::addObject()). Thread only.
    PortObjectId add(PortObject object);
    /// @brief Removes object @p id, and destroys its functions before returning
    ///        (ThreadPort::removeObject()). Thread only.
    void remove(PortObjectId id);
    /// @brief The objects, in the order added, for a walk of the tree; frees the slotTable of
    ///        objects removed since the walk before. Main thread.
    std::vector<Shown> shown();
    /// @brief The id of the object whose stand-in has key @p key, if there is one.
    std::optional<std::uint64_t> idOfKey(quintptr key);

    /// @brief Reads object @p id now, on the thread, into its cached values. Thread only.
    /// @return false if there is no such object (it was removed).
    bool readObject(std::uint64_t id);
    /// @brief Writes value @p valueName of object @p id, on the thread. @return Whether it
    ///        did; with @p error set if its function threw.
    bool writeObject(std::uint64_t id, const std::string &valueName, const Value &value,
                     std::string *error);
    /// @brief What invokeObject() did.
    struct Invoked
    {
        /// @brief How it went.
        enum class Outcome {
            Called, ///< The method ran; result holds what it returned.
            Removed, ///< There is no such object (it was removed).
            NoMethod, ///< It has no method of that name.
            WrongCount, ///< It has, with another number of arguments.
            WrongNames, ///< It has, with other names; error says which (design 0164).
            NoOverload, ///< None of its methods of that name fits; error names them (0177).
            Ambiguous, ///< More than one fits; error says which (design 0177).
            WrongKind, ///< An argument isn't of its kind; error says which (design 0192).
            Threw, ///< The method threw; error holds what.
        };
        Outcome outcome = Outcome::Removed; ///< How it went.
        Value result; ///< What it returned.
        std::optional<Values> results; ///< What callForValues() returned, if it was called.
        std::optional<PortRows> rows; ///< What callForRows() returned, if it was called.
        std::string error; ///< What it threw, which names were wrong, or which overloads.
        std::vector<std::string> signatures; ///< Its methods, for the errors.
        double durationMs = 0; ///< How long the method ran, if it ran (design 0178).
    };
    /// @brief Calls method @p method of object @p id with @p arguments, in order, or with
    ///        @p byName, if given, on the thread. Thread only.
    Invoked invokeObject(std::uint64_t id, const std::string &method,
                         const std::vector<Value> &arguments,
                         const std::optional<Values> &byName = std::nullopt);
    /// @brief Object @p id's methods, as "name(argument, ...)"; empty if it has none or
    ///        isn't there. Any thread: copies names only.
    std::vector<std::string> methodSignatures(std::uint64_t id);
    /// @brief Object @p id's methods, each as "name(argument, ...)", then ": " and its
    ///        description if it has one (design 0181). Any thread: copies text only.
    std::vector<std::string> methodLines(std::uint64_t id);
    /// @brief Object @p id's description; empty if it has none or isn't there (design 0181).
    ///        Any thread.
    std::string description(std::uint64_t id);
    /// @brief The names of object @p id's values that can be set (design 0187): std::nullopt
    ///        if any can (a write function and no settable list); none without a write
    ///        function, or if it isn't there. Any thread.
    std::optional<std::vector<std::string>> settable(std::uint64_t id);
    /// @brief Whether object @p id has rows to read. Any thread.
    bool hasRows(std::uint64_t id);
    /// @brief What readRows() read.
    struct RowsRead
    {
        /// @brief How it went.
        enum class Outcome {
            Read, ///< rows holds what it gave, or nothing if it has no rows now.
            Removed, ///< There is no such object (it was removed).
            NoRows, ///< It has no rows function.
            Threw, ///< Its rows function threw; error holds what.
        };
        Outcome outcome = Outcome::Removed; ///< How it went.
        std::optional<PortRows> rows; ///< What it gave.
        std::string error; ///< What it threw.
    };
    /// @brief Rows @p first to at most @p first + @p count - 1 of object @p id's table, on
    ///        the thread. Thread only.
    RowsRead readRows(std::uint64_t id, int first, int count);

    /// @brief The cached values of object @p id: as of the last read. Any thread.
    Values cachedValues(std::uint64_t id);
    /// @brief The ids of the objects now. Any thread.
    std::vector<std::uint64_t> ids();
    /// @brief Reads every object now, updating what the tree shows, and returns each one's
    ///        name and values, in the tree's order. On the port's thread.
    std::vector<std::pair<std::string, Values>> readAll();
    /// @brief Queues a read of every object, unless one is queued. Any thread.
    void refreshSoon();

    // --- surfaces (design 0158)
    /// @brief Adds @p surface, replacing one of the same name (ThreadPort::addSurface()).
    /// @return Its id, new even when it replaced one (design 0192).
    SurfaceId addSurface(Surface surface);
    /// @brief Removes the surface called @p name (ThreadPort::removeSurface()).
    void removeSurface(const std::string &name);
    /// @brief Removes surface @p id, if it is one of this port's.
    void removeSurface(SurfaceId id);
    /// @brief The names of its surfaces, in the order added. Any thread.
    std::vector<std::string> surfaceNames();
    /// @brief What the tools need to know of a surface to find it.
    struct SurfaceInputs
    {
        std::string name; ///< Its name.
        bool input = false; ///< It has an input function (design 0169).
        int gamepads = 0; ///< How many gamepads it takes (design 0176).
    };
    /// @brief Its surfaces, in the order added, each with what it takes. Any thread.
    std::vector<SurfaceInputs> surfaceInputs();
    /// @brief How a call of a surface's function went.
    struct SurfaceCall
    {
        /// @brief What happened.
        enum class Outcome {
            Removed, ///< No surface of that name, or it has no such function.
            Called, ///< It was called.
            Threw, ///< It threw: error says what.
        };
        Outcome outcome = Outcome::Removed; ///< What happened.
        std::string error; ///< What it threw.
    };
    /// @brief Calls @p use with a copy of surface @p name, catching what it throws. On the
    ///        port's thread.
    SurfaceCall withSurface(const std::string &name,
                            const std::function<void(const Surface &)> &use);
    /// @brief The size of surface @p name, into @p size. On the port's thread.
    SurfaceCall surfaceSize(const std::string &name, SurfaceSize &size);
    /// @brief Gives @p event to surface @p name; @p taken says whether it took it. On the
    ///        port's thread.
    SurfaceCall deliver(const std::string &name, const InputEvent &event, bool &taken);
    /// @brief Calls the handover function, if there is one, with @p turn, catching what it
    ///        throws (design 0183). On the port's thread.
    void callHandover(const PortHandover &turn);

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
    std::shared_ptr<const PortRequestState> current; ///< What begin() noted, while it runs.
    /// @brief A function setWake() set, and how many calls of it are running, outside the
    ///        lock. Each setWake() makes a new one, so it waits for the calls of the one it
    ///        replaces only, not for those of the new one.
    struct Wake
    {
        std::function<void()> call; ///< The function; moved out once retired.
        int running = 0; ///< Calls of it running now (under mutex).
    };
    std::shared_ptr<Wake> wake; ///< setWake()'s, or null.
    std::condition_variable wakeDone; ///< A call of a wake function returned.
    /// @brief Waits, with @p lock on mutex, until no call of @p old is running, and returns
    ///        its function, for the caller to destroy outside the lock: once the owner has
    ///        it back, nothing of it, its captures included, is used or destroyed elsewhere.
    std::function<void()> retire(std::unique_lock<std::mutex> &lock,
                                 const std::shared_ptr<Wake> &old);
    /// @brief An object and what Sonde keeps of it.
    struct Entry
    {
        std::uint64_t id = 0; ///< Its id: generation << 32 | slot.
        quintptr key = 0; ///< Its stand-in's key (keyFor(id)).
        PortObject object; ///< What the thread gave.
        Values cache; ///< Its values, as last read.
        bool seen = false; ///< A walk of the tree gave it, so a stand-in may hold its key.
    };
    /// @brief A slot of the indirection table: its generation, and where its object is in
    ///        entries, if it has one (design 0102, decision 1).
    struct Slot
    {
        std::uint32_t generation = 0; ///< Bumped each time the slot is given out.
        std::optional<std::size_t> entry; ///< Where its object is in entries.
    };
    std::vector<Entry> entries; ///< The objects, in the order added: the tree's order.
    std::vector<Slot> slotTable; ///< By slot number.
    std::vector<std::uint32_t> freeSlots; ///< Slots with no object, ready to give out.
    /// @brief Slots of removed objects that a walk had given: a stand-in may still hold
    ///        their key, so they wait for the next walk before they are free.
    std::vector<std::uint32_t> resting;
    bool refreshQueued = false; ///< A refreshSoon() read is waiting.
    std::vector<Surface> surfaces; ///< Its surfaces, in the order added (design 0158).
    std::vector<std::uint64_t> surfaceIds; ///< Each surface's id, as surfaces (design 0192).
    std::uint64_t lastSurfaceId = 0; ///< The id given last; 0 names nothing.
    /// @brief ThreadPort::setHandover()'s function, or empty (design 0183).
    std::function<void(const PortHandover &)> handover;

    /// @brief The stand-in key of id @p id: the whole id where a quintptr holds 64 bits;
    ///        else the slot's low 16 bits and the generation's.
    static quintptr keyFor(std::uint64_t id);
    /// @brief Where object @p id is in entries, if it is there. With mutex held.
    std::optional<std::size_t> find(std::uint64_t id) const;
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

/// @brief The port, and id of the object, that stand-in @p object shows; or none. Main
///        thread.
std::optional<std::pair<std::shared_ptr<PortState>, std::uint64_t>>
portObjectOf(const QObject *object);

/// @brief Whether a request posted to a port has started on its thread, or was given up
///        first: one or the other, never both; and since when it runs. Any thread.
class PortRequestState
{
public:
    using Clock = std::chrono::steady_clock; ///< What its times are measured on.

    PortRequestState() = default;
    /// @brief A request that is @p what, as a call that waits behind it names it: such as
    ///        "object_invoke of step on sim_stats" (design 0174).
    explicit PortRequestState(std::string what) : m_what(std::move(what)) { }

    /// @brief On the port's thread, before the request runs. @return false: it was given
    ///        up, and must not run.
    bool start()
    {
        // Before the state, so that whoever sees it started sees when.
        m_startedAt.store(Clock::now().time_since_epoch().count(), std::memory_order_relaxed);
        int pending = Pending;
        return m_state.compare_exchange_strong(pending, Started);
    }
    /// @brief When the call gives up on it. @return false: it has already started.
    bool abandon()
    {
        int pending = Pending;
        return m_state.compare_exchange_strong(pending, Abandoned);
    }
    /// @brief Whether it has started.
    bool started() const { return m_state.load() == Started; }
    /// @brief Whether it was given up.
    bool abandoned() const { return m_state.load() == Abandoned; }
    /// @brief How long it has run, if it has started; else zero.
    std::chrono::milliseconds runningFor() const
    {
        if (!started())
            return std::chrono::milliseconds::zero();
        const Clock::time_point at{ Clock::duration{
                m_startedAt.load(std::memory_order_relaxed) } };
        return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - at);
    }
    /// @brief What it is; may be empty.
    const std::string &what() const { return m_what; }

private:
    enum : int { Pending, Started, Abandoned }; ///< Where the request is.
    std::atomic<int> m_state{ Pending }; ///< Pending until start() or abandon() wins.
    std::atomic<Clock::rep> m_startedAt{ 0 }; ///< When start() was called.
    const std::string m_what; ///< See what().
};

/// @brief Watches @p request, which @p call posted to @p port, whose thread shows @p o
///        (design 0174). If it hasn't started within @p server's guiResponseTimeout, the
///        thread didn't pump (design 0062): the request is given up, so that it never runs
///        later, and @p call fails, naming what the port is running if it is. Once started, it
///        runs on: @p call gets progress every 5 s, and if it runs for blockedCallTimeout,
///        @p call fails, saying that it goes on. @p context is the call's, taken before the
///        request was posted.
void failIfNotPumped(const ToolCall &call, const Server &server, const QObject *context,
                     const QObject *o, const std::shared_ptr<PortState> &port,
                     const std::shared_ptr<PortRequestState> &request);
/// @brief Reads the port objects that stand-ins @p standIns show, each on its port's thread,
///        and refreshes the stand-ins; then runs @p then here, with the names of the threads
///        that didn't pump within @p server's guiResponseTimeout, whose objects stay as last
///        read (design 0165). @p then runs at once if none is a port object's; never if
///        @p context goes first. Main thread.
void readPortObjects(const QList<QPointer<QObject>> &standIns, const Server &server,
                     const QObject *context, std::function<void(const QStringList &late)> then);
/// @brief Notes that a port object has rows: model_read appears where only port objects
///        give it rows (design 0102). Any thread.
void portObjectHasRows();
/// @brief Notes that a port has a surface: the input tools appear where Qt GUI's don't
///        (design 0158), and input_gamepad if it @p takesGamepads (design 0176). Any thread.
void portHasSurface(bool takesGamepads);
/// @brief The live ports that have a surface, in the order made (design 0158). Any thread.
std::vector<std::shared_ptr<PortState>> portsWithSurfaces();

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
