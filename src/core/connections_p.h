#pragma once

/// @file connections_p.h
/// @brief Private: what an object's signals are connected to, read from QtCore's private
///        connection lists through a copied layout, as QMetaObject::activate() reads them
///        (design 0125).

#include <sonde/sonde_core_export.h>

#include <QtCore/QJsonObject>
#include <QtCore/QJsonValue>
#include <QtCore/QList>
#include <QtCore/QObject>
#include <QtCore/QPointer>
#include <QtCore/QString>
#include <QtCore/QThread>

#include <atomic>
#include <chrono>
#include <functional>

namespace Sonde::Detail {

/// @brief The end of QtCore's private QObjectPrivate::Connection: what is written as the
///        connection is made, and read by value.
struct ConnectionTail
{
    ushort methodOffset; ///< The slot's class's method offset.
    ushort methodRelative; ///< The slot's index in its class.
    signed int signalIndex : 27; ///< The signal, as Qt's callbacks number it.
    ushort connectionType : 2; ///< 0 auto, 1 direct, 2 queued, 3 blocking queued.
    ushort isSlotObject : 1; ///< Whether slotObjOrCallFunction is a slot object.
    ushort ownArgumentTypes : 1; ///< Whether argumentTypes is its own.
    ushort isSingleShot : 1; ///< Qt::SingleShotConnection.
};

/// @brief The layout of QtCore's private QObjectPrivate::Connection (qobject_p_p.h), the
///        same from Qt 6.8 to 6.12 (6.8's id is a plain uint, of the same size). Only a map
///        of where the fields are; checked against the private header where it is installed,
///        and at run time before it is relied on.
struct ConnectionLayout
{
    void *next; ///< ConnectionOrSignalVector's union: the receiver's list, or the orphans'.
    void **prev; ///< The receiver's list.
    std::atomic<void *> nextConnectionList; ///< The next connection of the same signal.
    void *prevConnectionList; ///< The previous one.
    QObject *sender; ///< The sender.
    std::atomic<QObject *> receiver; ///< The receiver; null once disconnected.
    std::atomic<void *> receiverThreadData; ///< The receiver's QThreadData; null once disconnected.
    void *slotObjOrCallFunction; ///< The slot object, or the receiver's static metacall.
    std::atomic<const int *> argumentTypes; ///< The queued arguments' types.
    std::atomic<int> ref; ///< Its reference count.
    std::atomic<unsigned> id; ///< Its number among the sender's connections.
    ConnectionTail tail; ///< The rest.
};

/// @brief The layout of QtCore's private QObjectPrivate::ConnectionData.
struct ConnectionDataLayout
{
    std::atomic<unsigned> currentConnectionId; ///< The highest id given.
    std::atomic<int> ref; ///< Held by the object, and by each activate() under way.
    std::atomic<void *> signalVector; ///< The SignalVector.
    void *senders; ///< Connections to this object's slots.
    void *currentSender; ///< The emission under way.
    std::atomic<quintptr> orphaned; ///< Connections and vectors to free.
};

/// @brief The layout of QtCore's private QObjectPrivate::SignalVector: a header, then one
///        ConnectionListLayout per signal, after one more for "every signal".
struct SignalVectorLayout
{
    void *nextInOrphanList; ///< ConnectionOrSignalVector's union.
    quintptr allocated; ///< How many signals it has lists for.
};

/// @brief The layout of QtCore's private QObjectPrivate::ConnectionList.
struct ConnectionListLayout
{
    std::atomic<void *> first; ///< The first connection.
    std::atomic<void *> last; ///< The last.
};

/// @brief Where QObjectPrivate keeps its thread data and its connection data, after
///        QObjectData (public) and the extra data pointer.
inline constexpr std::size_t kThreadDataOffset = sizeof(QObjectData) + sizeof(void *);
/// @brief See kThreadDataOffset.
inline constexpr std::size_t kConnectionsOffset = sizeof(QObjectData) + 2 * sizeof(void *);

/// @brief One connection of a signal, as read on the sender's thread.
struct ConnectionFacts
{
    const QObject *receiver = nullptr; ///< The receiver: read through only when sameThread.
    bool sameThread = false; ///< Whether the receiver is of the sender's thread.
    bool sondes = false; ///< One of Sonde's own (a watch's, a trace's, a name copy's).
    // The rest is known only when sameThread (design 0125, D3′).
    int type = 0; ///< 0 auto, 1 direct, 2 queued, 3 blocking queued.
    bool isSlotObject = false; ///< A functor, a lambda, or a member-function pointer.
    int method = -1; ///< The receiver's method, when not a slot object.
    QJsonValue function; ///< The slot object's function, named as traces name it (0113).
    const void *slotObject = nullptr; ///< The slot object, while the sender's list holds it.
};

/// @brief Why this Qt's connection lists can't be read, or empty: checked once, on the main
///        thread, by connecting two of Sonde's own objects and reading the connections back.
SONDE_CORE_EXPORT QString connectionsProblem();

/// @brief The connections of the signals of @p sender at @p signalIndexes (Qt's signal
///        indexes), each list in the order Qt calls them. Called on @p sender's thread,
///        after connectionsProblem() said none.
SONDE_CORE_EXPORT QList<QList<ConnectionFacts>> connectionsOf(const QObject *sender,
                                                              const QList<int> &signalIndexes);

/// @brief Tests only: makes connectionsProblem() report @p problem; empty checks again.
SONDE_CORE_EXPORT void forceConnectionsProblemForTest(const QString &problem);

/// @brief The id of the object at @p address as idFor() would give it, without reading the
///        object or remembering it: for an object of another thread, which may be going.
///        Defined with idFor(), in objecttree.cpp.
QString idForAddress(const void *address);

/// @brief One connection, described: what object_inspect shows of it (design 0125), and what
///        a trace's unseen deliveries are named by (design 0126).
struct ConnectionRow
{
    QString receiver; ///< The receiver's id.
    QString description; ///< The receiver, described; "an object of another thread" for one.
    QString slot; ///< A method's signature; empty for a function, or another thread's.
    QJsonValue function; ///< A slot object's function, as traces name it; else undefined.
    QString type; ///< auto, direct, queued or blocking queued; empty for another thread's.
    bool otherThread = false; ///< Its receiver is of another thread: only its id is known.

    /// @brief What is called, as text: the slot, or the function's name, or its module and
    ///        offset; empty for another thread's receiver.
    QString callee() const;
    /// @brief "-> receiver  callee  type", as object_inspect lists it.
    QString line() const;
    /// @brief As data: receiver, description, then slot and type, or otherThread.
    QJsonObject toJson() const;
};

/// @brief @p fact, described. On the sender's thread, where it was read.
ConnectionRow describeConnection(const ConnectionFacts &fact);

/// @brief The connections of some signals of one object, to be read on its thread.
struct ConnectionRequest
{
    QPointer<QObject> sender; ///< Taken on the main thread; null if it has gone.
    QList<int> signalIndexes; ///< Qt's signal indexes.
    /// @brief The sender's thread, as recorded on this thread when the sender was set up: the
    ///        read goes there without touching the sender here, where another thread may be
    ///        destroying it. Null once that thread's QThread is gone.
    QPointer<QThread> thread;
    QString why; ///< When set, not read, for this reason.
};

/// @brief What came back for one ConnectionRequest.
struct ConnectionAnswer
{
    /// @brief For each signal, its connections less Sonde's own, in the order Qt calls them.
    QList<QList<ConnectionRow>> rows;
    QString why; ///< Why there are none, when they couldn't be read; else empty.
};

/// @brief Reads @p requests, each on its sender's thread: at once for this thread's, else
///        through the thread's port (design 0062) or its event loop. Calls @p done on this
///        thread, with the answers in order, when all have come, or after @p limit (0: no limit),
///        when those not come say why; at once if every sender is of this thread. Dropped if
///        @p context goes first. Main thread.
void readConnections(const QList<ConnectionRequest> &requests, QObject *context,
                     std::chrono::milliseconds limit,
                     std::function<void(const QList<ConnectionAnswer> &)> done);

} // namespace Sonde::Detail
