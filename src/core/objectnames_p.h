#pragma once

/// @file objectnames_p.h
/// @brief Private: copies of the names of other threads' objects, each read on the object's
///        own thread and kept current by its objectNameChanged (design 0119). Qt 6's
///        objectName() is a bindable property, which no other thread may read.

#include <QtCore/QHash>
#include <QtCore/QList>
#include <QtCore/QMutex>
#include <QtCore/QObject>
#include <QtCore/QPointer>
#include <QtCore/QSet>
#include <QtCore/QString>

#include <chrono>
#include <cstdint>
#include <functional>
#include <optional>
#include <vector>

QT_FORWARD_DECLARE_CLASS(QThread)

namespace Sonde::Detail {

/// @brief The copies, one per object of another thread that a roots provider returned, and
///        one per object of the GUI thread that another thread asked about.
///        watch() and waitForComing() on the GUI thread; name() and state() on any thread.
class ObjectNames
{
public:
    /// @brief Where an object's copy is.
    enum class State {
        Unwatched, ///< Never watched: an object of this thread, or one no provider gave.
        Coming, ///< Asked for; its thread hasn't answered yet.
        Known, ///< Read on its thread.
        Unanswerable, ///< Its thread can't answer (no event loop, no port) or didn't in time.
    };

    /// @brief The one instance. It is never destroyed: objects of other threads may still
    ///        tell it their names, or that they are gone, as the process exits.
    static ObjectNames &get();

    /// @brief Starts keeping a copy of @p object's name, if it is of another thread and not
    ///        watched yet: connects its objectNameChanged and destroyed, then asks its thread,
    ///        through the thread's port or its event loop, for the name. GUI thread.
    void watch(QObject *object);
    /// @brief Has the GUI thread keep a copy of @p object's name, an object of the GUI
    ///        thread, for other threads to read; once, however often it is asked. Another
    ///        thread, while @p object is alive.
    void askForGuiCopy(const QObject *object);
    /// @brief The copy of @p object's name, if one has arrived. Any thread.
    std::optional<QString> name(const QObject *object) const;
    /// @brief Where @p object's copy is. Any thread.
    State state(const QObject *object) const;

    /// @brief If any copy is coming, calls @p then on the GUI thread once every such copy has
    ///        arrived, or after @p limit, and returns true; copies still coming then count as
    ///        unanswerable until they arrive. A copy another call is waiting for is waited for
    ///        with it, no longer than that call waits. @p then is dropped if @p context is
    ///        destroyed first.
    ///        @return false, without calling @p then, if there is nothing to wait for.
    bool waitForComing(std::chrono::milliseconds limit, QObject *context,
                       std::function<void()> then);

    /// @brief The threads of the objects in @p candidates whose names can't be read, by name,
    ///        each once. GUI thread.
    QStringList unanswerableThreads(const QList<QObject *> &candidates) const;

private:
    ObjectNames() = default;

    /// @brief What is kept of one object.
    struct Entry
    {
        QPointer<QObject> object; ///< Null once the object is gone, even if forget() never
        ///< ran: destroyed before its connection was made, its address may be reused.
        QString name; ///< The copy, once Known.
        State state = State::Coming; ///< Where it is.
    };
    /// @brief A copy a call waits for.
    struct Awaited
    {
        const QObject *key = nullptr; ///< Its entry's key.
        QPointer<QObject> object; ///< Null once it is gone: then it is in.
    };
    /// @brief A call waiting for copies.
    struct Waiter
    {
        std::uint64_t id = 0; ///< Its timer's key.
        std::vector<Awaited> objects; ///< The copies it waits for.
        QPointer<QObject> context; ///< Its lifetime.
        std::function<void()> then; ///< What runs when they are in.
    };

    /// @brief m_context, made on first use and counted as one of Sonde's own receivers: the
    ///        copies' connections go to it. GUI thread.
    QObject *ownContext();
    /// @brief @p object's entry, unless there is none or it is of an object now gone. Locked.
    QHash<const QObject *, Entry>::const_iterator liveEntry(const QObject *object) const;
    /// @brief Starts keeping the copy asked for of the object @p key, an object of this, the
    ///        GUI thread, unless @p guard says it is gone.
    void keepGuiCopy(const QObject *key, const QPointer<QObject> &guard);
    /// @brief Records @p name as @p object's, from its own thread.
    void arrived(const QObject *object, const QString &name);
    /// @brief Forgets @p object, from its own thread, as it is destroyed.
    void forget(const QObject *object);
    /// @brief Marks @p object unanswerable, if its copy is still coming.
    void giveUp(const QObject *object);
    /// @brief Has the GUI thread look at the waiters soon. Any thread.
    void wake();
    /// @brief Runs the waiters whose copies are all in; with @p timedOut, waiter @p id too,
    ///        giving up on what it still waits for. GUI thread.
    void runWaiters(std::uint64_t timedOut = 0);

    mutable QMutex m_mutex; ///< Guards m_entries and m_asked.
    QHash<const QObject *, Entry> m_entries; ///< By object.
    QSet<const QObject *> m_asked; ///< GUI-thread objects whose copy is asked for, not made.
    QObject *m_context = nullptr; ///< On the GUI thread, for queued work there; never freed.
    std::vector<Waiter> m_waiters; ///< GUI thread only.
    std::uint64_t m_nextWaiter = 1; ///< GUI thread only.
};

/// @brief @p object's name, read safely from this thread: objectName() when @p object is this
///        thread's, else the copy, or an empty string while there is none (design 0119). On
///        another thread, an object of the GUI thread with no copy gets one asked for, so a
///        later call has it.
QString nameOf(const QObject *object);

/// @brief The name of @p thread, read safely from this thread as nameOf() reads an object's:
///        "an unnamed thread" if it has none, "a thread whose name isn't known" while there
///        is no copy. A QThread object belongs to the thread that made it, usually the main
///        one, which may rename it at any time.
QString threadName(const QThread *thread);

} // namespace Sonde::Detail
