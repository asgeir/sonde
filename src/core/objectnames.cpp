// Copies of the names of other threads' objects (design 0119).

#include "objectnames_p.h"
#include "threadport_p.h"

#include <QtCore/QAbstractEventDispatcher>
#include <QtCore/QMutexLocker>
#include <QtCore/QThread>
#include <QtCore/QTimer>

#include <algorithm>

namespace Sonde::Detail {

ObjectNames &ObjectNames::get()
{
    // Never destroyed (see the declaration).
    static auto *const names = new ObjectNames; // NOLINT(cppcoreguidelines-owning-memory)
    return *names;
}

void ObjectNames::watch(QObject *object)
{
    if (!object || object->thread() == QThread::currentThread())
        return;
    {
        const QMutexLocker lock(&m_mutex);
        // An entry whose object is gone is another object's that died before its destroyed
        // was connected: this one, at the same address, starts afresh.
        if (liveEntry(object) != m_entries.cend())
            return;
        m_entries.insert(object, Entry{ QPointer<QObject>(object), { }, State::Coming });
    }
    if (!m_context)
        m_context = new QObject; // NOLINT(cppcoreguidelines-owning-memory): never freed
    // Direct connections, with no context: each runs on the object's own thread, as it
    // emits. The copy is written there, under the mutex. Connected before the name is asked
    // for, so a rename meanwhile isn't missed; both run on that thread, in order.
    QObject::connect(
            object, &QObject::objectNameChanged, object,
            [this, object](const QString &name) { arrived(object, name); }, Qt::DirectConnection);
    QObject::connect(
            object, &QObject::destroyed, object, [this, object] { forget(object); },
            Qt::DirectConnection);

    const QThread *thread = object->thread();
    auto read = [this, guard = QPointer<QObject>(object)] {
        if (guard)
            arrived(guard.data(), guard->objectName());
    };
    if (const auto port = portForThread(thread)) {
        // A thread without an event loop that pumps a port (design 0062).
        if (!port->post({ std::move(read), { } }))
            giveUp(object);
    } else if (!thread || thread->isFinished()) {
        // Nothing could run the read. A missing event dispatcher says nothing: a QThread
        // just started makes its own a moment later, on that thread, and the read waits
        // in its queue meanwhile. A std::thread, which never makes one, is found out by
        // the wait's limit, as a QThread that never runs its events is.
        giveUp(object);
    } else {
        // Posted to the object, so it goes with it if it moves, and is dropped if it dies.
        QMetaObject::invokeMethod(object, std::move(read), Qt::QueuedConnection);
    }
}

QHash<const QObject *, ObjectNames::Entry>::const_iterator
ObjectNames::liveEntry(const QObject *object) const
{
    const auto it = m_entries.constFind(object);
    return it == m_entries.cend() || it->object.isNull() ? m_entries.cend() : it;
}

std::optional<QString> ObjectNames::name(const QObject *object) const
{
    const QMutexLocker lock(&m_mutex);
    const auto it = liveEntry(object);
    if (it == m_entries.cend() || it->state != State::Known)
        return std::nullopt;
    return it->name;
}

ObjectNames::State ObjectNames::state(const QObject *object) const
{
    const QMutexLocker lock(&m_mutex);
    const auto it = liveEntry(object);
    return it == m_entries.cend() ? State::Unwatched : it->state;
}

bool ObjectNames::waitForComing(std::chrono::milliseconds limit, QObject *context,
                                std::function<void()> then)
{
    Waiter waiter;
    {
        const QMutexLocker lock(&m_mutex);
        // Every copy still coming, those another call waits for too: that call's limit
        // gives up on them no later than its own, and this one is no slower than it.
        for (auto it = m_entries.cbegin(); it != m_entries.cend(); ++it) {
            if (it->state == State::Coming && !it->object.isNull())
                waiter.objects.push_back({ it.key(), it->object });
        }
    }
    if (waiter.objects.empty())
        return false;
    waiter.id = m_nextWaiter++;
    waiter.context = context;
    waiter.then = std::move(then);
    const std::uint64_t id = waiter.id;
    m_waiters.push_back(std::move(waiter));
    QTimer::singleShot(limit, m_context, [this, id] { runWaiters(id); });
    // A copy may have arrived between the read of the states and now.
    runWaiters();
    return true;
}

QStringList ObjectNames::unanswerableThreads(const QList<QObject *> &candidates) const
{
    QStringList out;
    for (const QObject *o : candidates) {
        if (state(o) != State::Unanswerable)
            continue;
        // The QThread object lives on the thread that made it, usually this one, and its
        // name is set before it starts (as threadOf() reads it).
        const QThread *t = o->thread();
        QString name = t ? t->objectName() : QString();
        if (name.isEmpty())
            name = QStringLiteral("an unnamed thread");
        if (!out.contains(name))
            out << name;
    }
    return out;
}

void ObjectNames::arrived(const QObject *object, const QString &name)
{
    {
        const QMutexLocker lock(&m_mutex);
        const auto it = m_entries.find(object);
        if (it == m_entries.end())
            return;
        it->name = name;
        it->state = State::Known;
    }
    wake();
}

void ObjectNames::forget(const QObject *object)
{
    {
        const QMutexLocker lock(&m_mutex);
        m_entries.remove(object);
    }
    wake();
}

void ObjectNames::giveUp(const QObject *object)
{
    const QMutexLocker lock(&m_mutex);
    if (const auto it = m_entries.find(object); it != m_entries.end() && it->state == State::Coming)
        it->state = State::Unanswerable;
}

void ObjectNames::wake()
{
    QMetaObject::invokeMethod(m_context, [this] { runWaiters(); }, Qt::QueuedConnection);
}

void ObjectNames::runWaiters(std::uint64_t timedOut)
{
    std::vector<std::function<void()>> ready;
    {
        const QMutexLocker lock(&m_mutex);
        for (auto w = m_waiters.begin(); w != m_waiters.end();) {
            const bool expired = w->id == timedOut;
            const auto coming = [this](const Awaited &a) {
                if (a.object.isNull())
                    return false; // gone: its address may be another object's now
                const auto it = m_entries.constFind(a.key);
                return it != m_entries.cend() && it->state == State::Coming;
            };
            const bool in = std::none_of(w->objects.cbegin(), w->objects.cend(), coming);
            if (!in && !expired) {
                ++w;
                continue;
            }
            for (const Awaited &a : w->objects) {
                if (a.object.isNull())
                    continue;
                if (const auto it = m_entries.find(a.key);
                    it != m_entries.end() && it->state == State::Coming) {
                    it->state = State::Unanswerable; // until it answers
                }
            }
            if (w->context)
                ready.push_back(std::move(w->then));
            w = m_waiters.erase(w);
        }
    }
    for (const auto &then : ready)
        then();
}

QString nameOf(const QObject *object)
{
    if (object->thread() == QThread::currentThread())
        return object->objectName();
    return ObjectNames::get().name(object).value_or(QString());
}

} // namespace Sonde::Detail
