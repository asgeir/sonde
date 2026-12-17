// What an object's signals are connected to (design 0125): QtCore's private connection
// lists, read through a copied layout the way QMetaObject::activate() reads them.

#include "connections_p.h"

#include "signalcapture_p.h"
#include "signalspy_p.h"

#include <QtCore/QMutex>
#include <QtCore/QThread>

#include <cstddef>
#include <cstring>

namespace Sonde::Detail {

namespace {

/// @brief Reaches QObject's protected d_ptr.
struct DataAccess : QObject
{
    /// @brief The member pointer to QObject::d_ptr.
    static auto data() { return &DataAccess::d_ptr; }
};

/// @brief @p object's QObjectPrivate, as bytes.
const char *privateOf(const QObject *object)
{
    return reinterpret_cast<const char *>((object->*DataAccess::data()).data());
}

/// @brief The atomic of type T at @p offset bytes into @p base: Qt's QAtomicInteger and
///        QAtomicPointer hold a std::atomic, and nothing else.
template <typename T>
std::atomic<T> &atomicAt(const void *base, std::size_t offset)
{
    // NOLINTBEGIN(cppcoreguidelines-pro-type-const-cast,cppcoreguidelines-pro-type-reinterpret-cast,cppcoreguidelines-pro-bounds-pointer-arithmetic)
    return *reinterpret_cast<std::atomic<T> *>(const_cast<char *>(static_cast<const char *>(base))
                                               + offset);
    // NOLINTEND(cppcoreguidelines-pro-type-const-cast,cppcoreguidelines-pro-type-reinterpret-cast,cppcoreguidelines-pro-bounds-pointer-arithmetic)
}

/// @brief What the check forces, for tests.
struct Forced
{
    QMutex mutex; ///< Guards problem.
    QString problem; ///< Reported instead of the check's own result when not empty.
};

/// @brief The one Forced.
Forced &forced()
{
    static Forced f;
    return f;
}

/// @brief Whether the check read a member-function pointer's connection back (design 0113).
std::atomic<bool> &memberReadable()
{
    static std::atomic<bool> readable{ false };
    return readable;
}

/// @brief The connections of @p signalIndex in @p vector, a SignalVector, as Qt calls them;
///        @p threadData is the sender's.
QList<ConnectionFacts> walkList(const char *vector, int signalIndex, const void *threadData)
{
    QList<ConnectionFacts> facts;
    quintptr allocated = 0;
    std::memcpy(&allocated, vector + offsetof(SignalVectorLayout, allocated), sizeof(allocated));
    if (signalIndex < 0 || static_cast<quintptr>(signalIndex) >= allocated)
        return facts;
    // The lists follow the header, the first for every signal.
    const char *list = vector + sizeof(SignalVectorLayout)
            + (static_cast<std::size_t>(signalIndex) + 1) * sizeof(ConnectionListLayout);
    const void *c = atomicAt<void *>(list, offsetof(ConnectionListLayout, first))
                            .load(std::memory_order_acquire);
    while (c) {
        const auto *receiver = atomicAt<QObject *>(c, offsetof(ConnectionLayout, receiver))
                                       .load(std::memory_order_acquire);
        if (receiver) { // else disconnected, though still in the list
            ConnectionFacts fact;
            fact.receiver = receiver;
            // Compared as a value: another thread's data may be released at any moment.
            fact.sameThread = atomicAt<void *>(c, offsetof(ConnectionLayout, receiverThreadData))
                                      .load(std::memory_order_relaxed)
                    == threadData;
            fact.sondes = SlotRecording::isOwnReceiver(receiver);
            if (fact.sameThread) {
                // Written as the connection was made; changed after only by the receiver's
                // destructor, which would run on this thread.
                ConnectionTail tail{ };
                std::memcpy(&tail, static_cast<const char *>(c) + offsetof(ConnectionLayout, tail),
                            sizeof(tail));
                void *slot = nullptr;
                std::memcpy(static_cast<void *>(&slot),
                            static_cast<const char *>(c)
                                    + offsetof(ConnectionLayout, slotObjOrCallFunction),
                            sizeof(slot));
                fact.type = tail.connectionType;
                fact.isSlotObject = tail.isSlotObject != 0;
                if (fact.isSlotObject) {
                    fact.slotObject = slot;
                    // Freed only with the orphans, which the reference held keeps.
                    fact.function = SlotRecording::slotObjectFunction(
                            slot, memberReadable().load(std::memory_order_relaxed));
                    fact.sondes = fact.sondes
                            || fact.function.toString().startsWith(QLatin1String("Sonde::"));
                } else {
                    fact.method = tail.methodOffset + tail.methodRelative;
                    fact.sondes =
                            fact.sondes || SlotRecording::isSondesReceiver(receiver, fact.method);
                }
            }
            facts << fact;
        }
        c = atomicAt<void *>(c, offsetof(ConnectionLayout, nextConnectionList))
                    .load(std::memory_order_acquire);
    }
    return facts;
}

/// @brief The connections at @p signalIndexes of @p sender, without the check.
QList<QList<ConnectionFacts>> walk(const QObject *sender, const QList<int> &signalIndexes)
{
    QList<QList<ConnectionFacts>> out(signalIndexes.size());
    const char *d = privateOf(sender);
    const void *threadData = atomicAt<void *>(d, kThreadDataOffset).load(std::memory_order_relaxed);
    const void *data = atomicAt<void *>(d, kConnectionsOffset).load(std::memory_order_acquire);
    if (!data)
        return out;
    // As activate() does: while this reference is held, connections disconnected meanwhile,
    // and signal vectors replaced, stay in the orphans' list and aren't freed.
    std::atomic<int> &ref = atomicAt<int>(data, offsetof(ConnectionDataLayout, ref));
    ref.fetch_add(1, std::memory_order_acq_rel);
    if (const void *vector = atomicAt<void *>(data, offsetof(ConnectionDataLayout, signalVector))
                                     .load(std::memory_order_acquire)) {
        for (qsizetype i = 0; i < signalIndexes.size(); ++i) {
            out.replace(
                    i,
                    walkList(static_cast<const char *>(vector), signalIndexes.at(i), threadData));
        }
    }
    // The object holds its own reference, so this is never the last; the orphans are freed
    // at Qt's next disconnect.
    ref.fetch_sub(1, std::memory_order_acq_rel);
    return out;
}

/// @brief The check: connects objects of its own, in each way a connection can be made, and
///        reads them back.
QString check()
{
    const QObject sender;
    const QObject receiver;
    const QObject memberReceiver;
    QThread elsewhere; // never started: only its thread data is wanted
    QObject other;
    other.moveToThread(&elsewhere);
    const auto member = &QObject::deleteLater;
    QObject::connect(&sender, SIGNAL(objectNameChanged(QString)), &receiver, SLOT(deleteLater()),
                     Qt::QueuedConnection);
    QObject::connect(&sender, &QObject::objectNameChanged, &receiver, [](const QString &) { });
    QObject::connect(&sender, &QObject::objectNameChanged, &memberReceiver, member,
                     Qt::QueuedConnection);
    QObject::connect(
            &sender, &QObject::objectNameChanged, &other, [](const QString &) { },
            Qt::DirectConnection);
    const int index =
            SlotRecording::signalIndexOf(QMetaMethod::fromSignal(&QObject::objectNameChanged));
    const int destroyed =
            SlotRecording::signalIndexOf(QMetaMethod::fromSignal(&QObject::destroyed));
    const QList<QList<ConnectionFacts>> read = walk(&sender, { index, destroyed });
    const QList<ConnectionFacts> &list = read.at(0);
    const bool matched = read.at(1).isEmpty() && list.size() == 4
            && list.at(0).receiver == &receiver && list.at(0).sameThread
            && list.at(0).type == Qt::QueuedConnection && !list.at(0).isSlotObject
            && list.at(0).method == QObject::staticMetaObject.indexOfSlot("deleteLater()")
            && list.at(1).receiver == &receiver && list.at(1).sameThread
            && list.at(1).type == Qt::AutoConnection && list.at(1).isSlotObject
            && list.at(2).receiver == &memberReceiver && list.at(2).isSlotObject
            && list.at(2).type == Qt::QueuedConnection && list.at(3).receiver == &other
            && !list.at(3).sameThread;
    if (!matched)
        return QStringLiteral("this Qt's connections aren't laid out as Sonde expects");
    // The member-function pointer, read back as 0113's check reads a queued call's: names
    // the member function, not only its class.
    MemberFunctionWords expected;
    static_assert(sizeof(member) >= sizeof(expected.ptr));
    std::memcpy(&expected.ptr, &member, sizeof(expected.ptr));
    memberReadable().store(readMemberFunction(list.at(2).slotObject).ptr == expected.ptr);
    return { };
}

} // namespace

QString connectionsProblem()
{
    {
        const QMutexLocker lock(&forced().mutex);
        if (!forced().problem.isEmpty())
            return forced().problem;
    }
    static const QString problem = check();
    return problem;
}

QList<QList<ConnectionFacts>> connectionsOf(const QObject *sender, const QList<int> &signalIndexes)
{
    return walk(sender, signalIndexes);
}

void forceConnectionsProblemForTest(const QString &problem)
{
    const QMutexLocker lock(&forced().mutex);
    forced().problem = problem;
}

} // namespace Sonde::Detail
