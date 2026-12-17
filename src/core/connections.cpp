// What an object's signals are connected to (design 0125): QtCore's private connection
// lists, read through a copied layout the way QMetaObject::activate() reads them.

#include "connections_p.h"

#include "objectnames_p.h"
#include "signalcapture_p.h"
#include "signalspy_p.h"
#include "threadport_p.h"

#include <sonde/objecttree.h>

#include <QtCore/QMutex>
#include <QtCore/QCoreApplication>
#include <QtCore/QMetaMethod>
#include <QtCore/QThread>
#include <QtCore/QTimer>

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

// --- Describing and reading on each sender's thread (designs 0125, 0126) -------------------

namespace Sonde::Detail {

namespace {

/// @brief A connection's type, as Qt::ConnectionType names it.
QString connectionTypeName(int type)
{
    switch (type) {
    case Qt::DirectConnection:
        return QStringLiteral("direct");
    case Qt::QueuedConnection:
        return QStringLiteral("queued");
    case Qt::BlockingQueuedConnection:
        return QStringLiteral("blocking queued");
    default:
        return QStringLiteral("auto");
    }
}

/// @brief Id, class and objectName of @p o, an object of this thread.
QString briefHere(const QObject *o)
{
    QString s = ObjectTree::idFor(o) + QLatin1Char(' ')
            + QString::fromLatin1(o->metaObject()->className());
    if (!o->objectName().isEmpty())
        s += QLatin1Char('#') + o->objectName();
    return s;
}

/// @brief What readConnections() is waiting for.
struct Reading
{
    QList<ConnectionAnswer> answers; ///< In the requests' order.
    QList<bool> come; ///< Which have.
    qsizetype pending = 0; ///< How many haven't.
    bool done = false; ///< done() has been called.
    std::function<void(const QList<ConnectionAnswer> &)> then; ///< Called once.

    /// @brief Calls then(), once, saying for those not come that their thread didn't answer.
    void finish()
    {
        if (done)
            return;
        done = true;
        qsizetype i = 0;
        for (ConnectionAnswer &answer : answers) {
            if (!come.at(i++))
                answer.why = QStringLiteral("its thread didn't answer in time");
        }
        then(answers);
    }
    /// @brief Takes answer @p i, and finishes if it was the last.
    void take(qsizetype i, ConnectionAnswer answer)
    {
        if (done || come.at(i))
            return;
        answers.replace(i, std::move(answer));
        come.replace(i, true);
        if (--pending == 0)
            finish();
    }
};

/// @brief The connections of @p indexes of @p sender, described; on its thread.
ConnectionAnswer readHere(const QObject *sender, const QList<int> &indexes)
{
    ConnectionAnswer answer;
    const QList<QList<ConnectionFacts>> read = connectionsOf(sender, indexes);
    for (const QList<ConnectionFacts> &list : read) {
        QList<ConnectionRow> rows;
        for (const ConnectionFacts &fact : list) {
            if (!fact.sondes)
                rows << describeConnection(fact);
        }
        answer.rows << rows;
    }
    return answer;
}

/// @brief Gives @p reading its answer @p i, on this (the main) thread, unless @p guard has
///        gone.
void answerHere(const std::shared_ptr<Reading> &reading, qsizetype i, ConnectionAnswer answer,
                const QPointer<QObject> &guard)
{
    // To the application, which outlives the context; the guard is checked there.
    QMetaObject::invokeMethod(
            QCoreApplication::instance(),
            [reading, guard, i, answer = std::move(answer)] {
                if (guard)
                    reading->take(i, answer);
            },
            Qt::QueuedConnection);
}

/// @brief Reads @p request on @p thread, its sender's, another than this one, for answer @p i.
///        Never touches the sender here: on its thread it may be being destroyed.
void readThere(const std::shared_ptr<Reading> &reading, qsizetype i,
               const ConnectionRequest &request, QThread *thread, const QPointer<QObject> &guard)
{
    const auto work = [reading, guard, i, sender = request.sender,
                       indexes = request.signalIndexes] {
        ConnectionAnswer answer;
        if (!sender) {
            answer.why = QStringLiteral("the object is gone");
        } else if (sender->thread() != QThread::currentThread()) {
            answer.why = QStringLiteral("it moved to another thread");
        } else {
            answer = readHere(sender.data(), indexes);
        }
        answerHere(reading, i, answer, guard);
    };
    const auto ended = [reading, guard, i] {
        ConnectionAnswer answer;
        answer.why = QStringLiteral("its thread has ended");
        answerHere(reading, i, answer, guard);
    };
    if (const auto port = portForThread(thread)) {
        // NOLINTBEGIN(clang-analyzer-cplusplus.NewDeleteLeaks): owned by the queue
        if (!port->post({ work, ended }))
            ended(); // the port has ended: post() calls neither
        // NOLINTEND(clang-analyzer-cplusplus.NewDeleteLeaks)
        return;
    }
    if (thread->isFinished()) {
        ended();
        return;
    }
    // Posted to an object of Sonde's own, moved to that thread, not to the sender. If the
    // thread never runs it, the limit answers, and the carrier stays.
    auto *carrier = new QObject; // NOLINT(cppcoreguidelines-owning-memory): deleted there
    carrier->moveToThread(thread);
    QMetaObject::invokeMethod(
            carrier,
            [work, carrier] {
                work();
                carrier->deleteLater();
            },
            Qt::QueuedConnection);
}

} // namespace

QString ConnectionRow::callee() const
{
    if (!slot.isEmpty())
        return slot;
    if (function.isString())
        return function.toString();
    const QJsonObject where = function.toObject();
    if (where.contains(QStringLiteral("module"))) {
        return QStringLiteral("a function in %1, at %2")
                .arg(where.value(QStringLiteral("module")).toString(),
                     where.value(QStringLiteral("offset")).toVariant().toString());
    }
    if (where.contains(QStringLiteral("address"))) {
        return QStringLiteral("a function at %1")
                .arg(where.value(QStringLiteral("address")).toVariant().toString());
    }
    return { };
}

QString ConnectionRow::line() const
{
    QString s = QStringLiteral("-> ") + description;
    if (const QString what = callee(); !what.isEmpty())
        s += QStringLiteral("  ") + what;
    if (!type.isEmpty())
        s += QStringLiteral("  ") + type;
    return s;
}

QJsonObject ConnectionRow::toJson() const
{
    QJsonObject row{ { QStringLiteral("receiver"), receiver },
                     { QStringLiteral("description"), description } };
    if (otherThread) {
        row.insert(QStringLiteral("otherThread"), true);
    } else {
        row.insert(QStringLiteral("slot"), callee());
        row.insert(QStringLiteral("type"), type);
    }
    return row;
}

ConnectionRow describeConnection(const ConnectionFacts &fact)
{
    ConnectionRow row;
    if (!fact.sameThread) {
        // Unread (design 0125, D3′): its id, and the copy of its name 0119 keeps, if any.
        row.otherThread = true;
        row.receiver = idForAddress(fact.receiver);
        row.description = row.receiver + QStringLiteral(" an object of another thread");
        const std::optional<QString> name = ObjectNames::get().name(fact.receiver);
        if (name && !name->isEmpty())
            row.description += QStringLiteral(" #") + *name;
        return row;
    }
    row.receiver = ObjectTree::idFor(fact.receiver);
    row.description = briefHere(fact.receiver);
    row.type = connectionTypeName(fact.type);
    if (fact.isSlotObject) {
        row.function = fact.function;
    } else {
        const QMetaMethod m = fact.receiver->metaObject()->method(fact.method);
        row.slot = m.isValid() ? QString::fromLatin1(m.methodSignature())
                               : QStringLiteral("method %1").arg(fact.method);
    }
    return row;
}

void readConnections(const QList<ConnectionRequest> &requests, QObject *context,
                     std::chrono::milliseconds limit,
                     std::function<void(const QList<ConnectionAnswer> &)> done)
{
    const auto reading = std::make_shared<Reading>();
    reading->answers.resize(requests.size());
    reading->come.fill(false, requests.size());
    reading->pending = requests.size();
    reading->then = std::move(done);
    if (requests.isEmpty()) {
        reading->finish();
        return;
    }
    const QString problem = connectionsProblem();
    const QPointer<QObject> guard(context);
    for (qsizetype i = 0; i < requests.size(); ++i) {
        const ConnectionRequest &request = requests.at(i);
        const QObject *sender = request.sender.data();
        QThread *thread = request.thread.data();
        ConnectionAnswer none;
        if (!problem.isEmpty()) {
            none.why = problem;
        } else if (!request.why.isEmpty()) {
            none.why = request.why;
        } else if (!sender) {
            none.why = QStringLiteral("the object is gone");
        } else if (!thread) {
            none.why = QStringLiteral("its thread has ended");
        } else if (thread == QThread::currentThread()) {
            // The sender is this thread's, so it can't be destroyed meanwhile.
            reading->take(i, readHere(sender, request.signalIndexes));
            continue;
        } else {
            readThere(reading, i, request, thread, guard);
            continue;
        }
        reading->take(i, none);
    }
    if (reading->done || limit <= std::chrono::milliseconds::zero())
        return; // 0: no limit, as for the server's other waits
    QTimer::singleShot(limit, context, [reading] { reading->finish(); });
}

} // namespace Sonde::Detail
