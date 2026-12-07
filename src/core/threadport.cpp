/// @file threadport.cpp
/// @brief Sonde::ThreadPort and Sonde::Snapshot, and how they show in the object tree
///        (design 0062).

#include "marks_p.h"
#include "threadport_p.h"

#include "standin_p.h"
#include "threadcheck_p.h"

#include <sonde/objecttree.h>
#include <sonde/standin.h>

#include <QtCore/QCoreApplication>
#include <QtCore/QSet>
#include <QtCore/QThread>

#include <algorithm>
#include <chrono>
#include <utility>

namespace Sonde {

namespace Detail {

namespace {

/// @brief Whether a QCoreApplication exists, for threads other than Qt's main one:
///        QCoreApplication::instance() reads a plain pointer, which Qt's main thread writes
///        as it makes and destroys the application (design 0068).
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
std::atomic<bool> g_qtRunning{ false };

/// @brief As the QCoreApplication goes.
void qtStopping()
{
    g_qtRunning.store(false, std::memory_order_release);
}

/// @brief As a QCoreApplication is made, on Qt's main thread.
void qtStarted()
{
    g_qtRunning.store(true, std::memory_order_release);
    qAddPostRoutine(qtStopping);
}

/// @brief Milliseconds on a steady clock.
std::int64_t nowMs()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(
                   std::chrono::steady_clock::now().time_since_epoch())
            .count();
}

/// @brief The live ports and snapshots, from any thread.
struct Registry
{
    std::mutex mutex; ///< Guards the lists.
    std::vector<std::weak_ptr<PortState>> ports; ///< Live ports, in order made.
    std::vector<std::weak_ptr<SnapshotState>> snapshots; ///< Live snapshots, in order made.
};

/// @brief The process-wide registry.
Registry &registry()
{
    // Never destroyed: a thread still running at exit may end its port after
    // static destructors have run.
    static auto *r = new Registry;
    return *r;
}

/// @brief The live ports.
std::vector<std::shared_ptr<PortState>> livePorts()
{
    Registry &r = registry();
    const std::scoped_lock lock(r.mutex);
    std::vector<std::shared_ptr<PortState>> out;
    for (const auto &w : r.ports) {
        if (auto p = w.lock())
            out.push_back(std::move(p));
    }
    return out;
}

/// @brief The live snapshots.
std::vector<std::shared_ptr<SnapshotState>> liveSnapshots()
{
    Registry &r = registry();
    const std::scoped_lock lock(r.mutex);
    std::vector<std::shared_ptr<SnapshotState>> out;
    for (const auto &w : r.snapshots) {
        if (auto s = w.lock())
            out.push_back(std::move(s));
    }
    return out;
}

/// @brief The key of the stand-in for @p state below the application object.
template <typename T>
quintptr keyOf(const T *state)
{
    return reinterpret_cast<quintptr>(
            state); // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast): an identity
}

/// @brief The class of a port's stand-in.
QString portClass()
{
    return QStringLiteral("Sonde::Thread");
}

/// @brief The stand-ins of a port's objects, below @p owner, the port's stand-in.
QObjectList portObjects(QObject *owner, const std::shared_ptr<PortState> &port)
{
    std::vector<PortObject> objects;
    {
        const std::scoped_lock lock(port->mutex);
        objects = port->objects;
    }
    QObjectList out;
    for (std::size_t i = 0; i < objects.size(); ++i) {
        StandInFacts facts;
        facts.className = QString::fromStdString(objects.at(i).className);
        facts.objectName = QString::fromStdString(objects.at(i).name);
        // As of the thread's last pump: read there, never here.
        facts.properties = [port, i] { return toVariantMap(port->cachedValues(i)); };
        out << ObjectTree::standIn(owner, i + 1, facts);
    }
    // Read again soon, for the next walk.
    port->refreshSoon();
    return out;
}

/// @brief What the stand-ins of ports and snapshots stand below: an object of Sonde's that
///        isn't in the tree. Not the application object, whose walk forgets the stand-ins its
///        children providers don't give, as these come from a roots provider.
QObject *threadsOwner()
{
    static QObject *owner = [] {
        auto *o = new QObject; // lives as long as the process
        o->setObjectName(QStringLiteral("sonde-threads"));
        return o;
    }();
    return owner;
}

/// @brief The keys of the stand-ins below threadsOwner() that the roots provider gave last
///        time (main thread only).
QSet<quintptr> &givenKeys()
{
    static QSet<quintptr> keys;
    return keys;
}

/// @brief The roots provider: a stand-in for each port and snapshot.
QObjectList threadRoots()
{
    QObjectList out;
    QObject *owner = threadsOwner();
    QSet<quintptr> keys;
    for (const auto &port : livePorts()) {
        StandInFacts facts;
        facts.className = portClass();
        facts.objectName = QString::fromStdString(port->name);
        facts.properties = [port] {
            const std::scoped_lock lock(port->mutex);
            return QVariantMap{
                { QStringLiteral("objects"), static_cast<qint64>(port->objects.size()) },
                { QStringLiteral("requestsWaiting"), static_cast<qint64>(port->queue.size()) }
            };
        };
        out << ObjectTree::standIn(owner, keyOf(port.get()), facts);
        keys.insert(keyOf(port.get()));
    }
    for (const auto &snapshot : liveSnapshots()) {
        StandInFacts facts;
        facts.className = QString::fromStdString(snapshot->className);
        facts.bases = QStringList{ QStringLiteral("Sonde::Snapshot") };
        facts.objectName = QString::fromStdString(snapshot->name);
        facts.properties = [snapshot] {
            const std::scoped_lock lock(snapshot->mutex);
            QVariantMap values = toVariantMap(snapshot->values);
            values.insert(QStringLiteral("updatedMsAgo"),
                          snapshot->publishedMs < 0
                                  ? QVariant()
                                  : QVariant::fromValue<qint64>(nowMs() - snapshot->publishedMs));
            return values;
        };
        out << ObjectTree::standIn(owner, keyOf(snapshot.get()), facts);
        keys.insert(keyOf(snapshot.get()));
    }
    // Those that ended go.
    for (const quintptr key : std::as_const(givenKeys())) {
        if (!keys.contains(key))
            forgetStandIn(owner, key);
    }
    givenKeys() = std::move(keys);
    return out;
}

/// @brief The children provider: a port's objects below its stand-in.
std::optional<QObjectList> threadChildren(QObject *o)
{
    const auto key = ObjectTree::standInKey(o);
    if (!key || ObjectTree::standInParent(o) != threadsOwner()
        || ObjectTree::standInClasses(o).value(0) != portClass()) {
        return std::nullopt;
    }
    for (const auto &port : livePorts()) {
        if (keyOf(port.get()) == *key)
            return portObjects(o, port);
    }
    return std::nullopt;
}

} // namespace

bool PortState::post(Request &&request)
{
    std::shared_ptr<Wake> wakeUp;
    {
        const std::scoped_lock lock(mutex);
        if (ended)
            return false;
        queue.push_back(std::move(request));
        pending.fetch_add(1);
        wakeUp = wake;
        if (wakeUp)
            ++wakeUp->running;
    }
    if (wakeUp) {
        // Outside the lock, so a wake may take its own locks. Its function stays until
        // running is back to 0: retire() waits for that before it moves it out.
        wakeUp->call();
        {
            const std::scoped_lock lock(mutex);
            --wakeUp->running;
        }
        wakeDone.notify_all();
    }
    return true;
}

std::function<void()> PortState::retire(std::unique_lock<std::mutex> &lock,
                                        const std::shared_ptr<Wake> &old)
{
    if (!old)
        return { };
    wakeDone.wait(lock, [&old] { return old->running == 0; });
    return std::move(old->call);
}

void PortState::findThread()
{
    if (thread.load(std::memory_order_relaxed) == nullptr
        && g_qtRunning.load(std::memory_order_acquire))
        thread.store(QThread::currentThread());
}

void PortState::pump()
{
    findThread();
    if (pending.load() == 0)
        return;
    std::deque<Request> taken;
    {
        const std::scoped_lock lock(mutex);
        taken.swap(queue);
        pending.store(0);
    }
    // Only what had come in: a request queued while these run waits for the next pump.
    for (const Request &r : taken) {
        if (r.run)
            r.run();
    }
}

void PortState::end()
{
    std::deque<Request> dropped;
    std::function<void()> lastWake; // destroyed outside the lock, after the requests
    {
        std::unique_lock lock(mutex);
        ended = true;
        dropped.swap(queue);
        pending.store(0);
        // A wake already called may still use what it captured.
        lastWake = retire(lock, std::exchange(wake, nullptr));
    }
    for (const Request &r : dropped) {
        if (r.dropped)
            r.dropped();
    }
}

void PortState::readObject(std::size_t index)
{
    std::function<Values()> read;
    {
        const std::scoped_lock lock(mutex);
        if (index >= objects.size())
            return;
        read = objects.at(index).read;
    }
    Values values = read ? read() : Values();
    const std::scoped_lock lock(mutex);
    if (cache.size() <= index)
        cache.resize(index + 1);
    cache.at(index) = std::move(values);
}

Values PortState::cachedValues(std::size_t index)
{
    const std::scoped_lock lock(mutex);
    return index < cache.size() ? cache.at(index) : Values();
}

void PortState::refreshSoon()
{
    {
        const std::scoped_lock lock(mutex);
        if (refreshQueued || ended)
            return;
        refreshQueued = true;
    }
    // Holds only a weak reference: a port that ends drops it.
    post({ [weak = weak_from_this()] {
              const auto self = weak.lock();
              if (!self)
                  return;
              std::size_t count = 0;
              {
                  const std::scoped_lock lock(self->mutex);
                  self->refreshQueued = false;
                  count = self->objects.size();
              }
              for (std::size_t i = 0; i < count; ++i)
                  self->readObject(i);
          },
           { } });
}

std::shared_ptr<PortState> portForThread(const QThread *thread)
{
    if (!thread)
        return nullptr;
    for (const auto &port : livePorts()) {
        if (port->thread.load() == thread)
            return port;
    }
    return nullptr;
}

std::optional<std::pair<std::shared_ptr<PortState>, std::size_t>>
portObjectOf(const QObject *object)
{
    const auto key = ObjectTree::standInKey(object);
    const QObject *owner = ObjectTree::standInParent(object);
    if (!key || !owner || ObjectTree::standInClasses(owner).value(0) != portClass())
        return std::nullopt;
    const auto ownerKey = ObjectTree::standInKey(owner);
    for (const auto &port : livePorts()) {
        if (ownerKey && keyOf(port.get()) == *ownerKey && *key >= 1)
            return std::make_pair(port, static_cast<std::size_t>(*key - 1));
    }
    return std::nullopt;
}

std::shared_ptr<PortState> portOfStandIn(const QObject *object, bool *isSnapshot)
{
    *isSnapshot = false;
    if (const auto portObject = portObjectOf(object))
        return portObject->first;
    const auto key = ObjectTree::standInKey(object);
    if (!key || ObjectTree::standInParent(object) != threadsOwner())
        return nullptr;
    for (const auto &port : livePorts()) {
        if (keyOf(port.get()) == *key)
            return port;
    }
    for (const auto &snapshot : liveSnapshots()) {
        if (keyOf(snapshot.get()) == *key)
            *isSnapshot = true;
    }
    return nullptr;
}

std::shared_ptr<SnapshotState> snapshotNamed(const std::string &name)
{
    for (const auto &snapshot : liveSnapshots()) {
        if (snapshot->name == name)
            return snapshot;
    }
    return nullptr;
}

std::shared_ptr<PortState> portNamed(const std::string &name)
{
    for (const auto &port : livePorts()) {
        if (port->name == name)
            return port;
    }
    return nullptr;
}

void installThreadPortTree()
{
    SONDE_CHECK_GUI_THREAD();
    static bool installed = false;
    if (installed)
        return;
    installed = true;
    threadsOwner(); // made here, on the main thread
    ObjectTree::addRootsProvider(QStringLiteral("sonde.threads"), threadRoots);
    ObjectTree::addChildrenProvider(QStringLiteral("sonde.threads"), threadChildren);
}

QVariant toVariant(const Value &value)
{
    return std::visit(
            [](const auto &v) -> QVariant {
                using T = std::decay_t<decltype(v)>;
                if constexpr (std::is_same_v<T, std::monostate>) {
                    return { };
                } else if constexpr (std::is_same_v<T, std::int64_t>) {
                    return QVariant::fromValue<qint64>(v);
                } else if constexpr (std::is_same_v<T, bool> || std::is_same_v<T, double>) {
                    return v;
                } else {
                    return QString::fromStdString(v);
                }
            },
            value.variant());
}

std::optional<Value> fromVariant(const QVariant &variant)
{
    switch (variant.metaType().id()) {
    case QMetaType::Bool:
        return Value(variant.toBool());
    case QMetaType::Int:
    case QMetaType::LongLong:
    case QMetaType::UInt:
    case QMetaType::ULongLong:
        return Value(static_cast<long long>(variant.toLongLong()));
    case QMetaType::Double:
    case QMetaType::Float:
        return Value(variant.toDouble());
    case QMetaType::QString:
        return Value(variant.toString().toStdString());
    case QMetaType::UnknownType:
        return Value();
    default:
        return std::nullopt;
    }
}

QVariantMap toVariantMap(const Values &values)
{
    QVariantMap out;
    for (const auto &[name, value] : values)
        out.insert(QString::fromStdString(name), toVariant(value));
    return out;
}

} // namespace Detail

// --- ThreadPort ---------------------------------------------------------------------------

ThreadPort::ThreadPort(std::string name) : d(std::make_shared<Detail::PortState>())
{
    d->name = std::move(name);
    Detail::setMarkThreadName(d->name);
    d->findThread();
    Detail::Registry &r = Detail::registry();
    const std::scoped_lock lock(r.mutex);
    r.ports.push_back(d);
}

ThreadPort::~ThreadPort()
{
    d->end();
    Detail::Registry &r = Detail::registry();
    const std::scoped_lock lock(r.mutex);
    r.ports.erase(std::remove_if(r.ports.begin(), r.ports.end(),
                                 [this](const std::weak_ptr<Detail::PortState> &w) {
                                     const auto p = w.lock();
                                     return !p || p == d;
                                 }),
                  r.ports.end());
}

void ThreadPort::setWake(std::function<void()> wake)
{
    auto next = wake ? std::make_shared<Detail::PortState::Wake>() : nullptr;
    if (next)
        next->call = std::move(wake);
    std::function<void()> previous;
    {
        std::unique_lock lock(d->mutex);
        // Only the previous one's calls are waited for: a request posted meanwhile calls
        // the new one, which may need a lock the caller holds.
        previous = d->retire(lock, std::exchange(d->wake, std::move(next)));
    }
    // previous goes here, outside the lock: its captures' destructors may take locks.
}

void ThreadPort::addObject(PortObject object)
{
    {
        const std::scoped_lock lock(d->mutex);
        d->objects.push_back(std::move(object));
    }
    // Read once now, on the thread, so the tree has values before the first pump.
    d->readObject(d->objects.size() - 1);
}

void ThreadPort::pump()
{
    d->pump();
}

// --- Snapshot -------------------------------------------------------------------------------

Snapshot::Snapshot(std::string name, std::string className)
    : d(std::make_shared<Detail::SnapshotState>())
{
    d->name = std::move(name);
    d->className = std::move(className);
    Detail::Registry &r = Detail::registry();
    const std::scoped_lock lock(r.mutex);
    r.snapshots.push_back(d);
}

Snapshot::~Snapshot()
{
    Detail::Registry &r = Detail::registry();
    const std::scoped_lock lock(r.mutex);
    r.snapshots.erase(std::remove_if(r.snapshots.begin(), r.snapshots.end(),
                                     [this](const std::weak_ptr<Detail::SnapshotState> &w) {
                                         const auto s = w.lock();
                                         return !s || s == d;
                                     }),
                      r.snapshots.end());
}

void Snapshot::publish(Values values)
{
    // Never waits: a reader holding the lock means this one is dropped.
    const std::unique_lock lock(d->mutex, std::try_to_lock);
    if (!lock.owns_lock())
        return;
    d->values = std::move(values);
    d->publishedMs = Detail::nowMs();
}

} // namespace Sonde

namespace {
/// @brief Sonde::Detail::qtStarted(), by a name Q_COREAPP_STARTUP_FUNCTION can take.
void sondeThreadPortQtStarted()
{
    Sonde::Detail::qtStarted();
}
} // namespace
Q_COREAPP_STARTUP_FUNCTION(sondeThreadPortQtStarted)
