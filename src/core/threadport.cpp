/// @file threadport.cpp
/// @brief Sonde::ThreadPort and Sonde::Snapshot, and how they show in the object tree
///        (design 0062).

#include "marks_p.h"
#include "surfacerecording_p.h"
#include "threadport_p.h"

#include "standin_p.h"
#include "threadcheck_p.h"

#include <sonde/objecttree.h>
#include <sonde/standin.h>

#include <QtCore/QCoreApplication>
#include <QtCore/QSet>
#include <QtCore/QThread>

#include <algorithm>
#include <cmath>
#include <chrono>
#include <exception>
#include <string>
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
    QObjectList out;
    // Only names are copied here: the functions stay with the thread (design 0102).
    for (const PortState::Shown &shown : port->shown()) {
        StandInFacts facts;
        facts.className = QString::fromStdString(shown.className);
        facts.objectName = QString::fromStdString(shown.name);
        // As of the thread's last pump: read there, never here.
        facts.properties = [port, key = shown.key] {
            const auto id = port->idOfKey(key);
            return id ? toVariantMap(port->cachedValues(*id)) : QVariantMap();
        };
        out << ObjectTree::standIn(owner, shown.key, facts);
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
                { QStringLiteral("objects"), static_cast<qint64>(port->entries.size()) },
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

/// @brief Runs @p f, a function the application gave; what it throws comes back as a
///        message instead of unwinding into the application's own loop (design 0102).
///        Built without exceptions (-fno-exceptions), Sonde can't catch: it just runs @p f.
template <typename F>
std::optional<std::string> guarded(F &&f)
{
#if defined(__cpp_exceptions) || defined(_CPPUNWIND)
    try {
        std::forward<F>(f)();
        return std::nullopt;
    } catch (const std::exception &e) {
        return std::string(e.what());
    } catch (...) {
        return std::string("an exception that isn't a std::exception");
    }
#else
    std::forward<F>(f)();
    return std::nullopt;
#endif
}

} // namespace

std::vector<std::shared_ptr<PortState>> portsWithSurfaces()
{
    std::vector<std::shared_ptr<PortState>> out;
    for (const auto &port : livePorts()) {
        const std::scoped_lock lock(port->mutex);
        if (!port->surfaces.empty())
            out.push_back(port);
    }
    return out;
}

quintptr PortState::keyFor(std::uint64_t id)
{
    if constexpr (sizeof(quintptr) >= sizeof(std::uint64_t)) {
        return static_cast<quintptr>(id);
    } else {
        const auto slot = static_cast<quintptr>(id & 0xffffU);
        const auto generation = static_cast<quintptr>((id >> 32U) & 0xffffU);
        return generation << 16U | slot;
    }
}

std::optional<std::size_t> PortState::find(std::uint64_t id) const
{
    const auto slot = static_cast<std::size_t>(id & 0xffffffffU);
    const auto generation = static_cast<std::uint32_t>(id >> 32U);
    if (id == 0 || slot >= slotTable.size() || slotTable.at(slot).generation != generation)
        return std::nullopt;
    return slotTable.at(slot).entry;
}

PortObjectId PortState::add(PortObject object)
{
    std::uint64_t id = 0;
    if (object.rows)
        portObjectHasRows(); // model_read, where Qt's doesn't come (design 0102)
    {
        const std::scoped_lock lock(mutex);
        std::uint32_t slot = 0;
        if (freeSlots.empty()) {
            slot = static_cast<std::uint32_t>(slotTable.size());
            slotTable.emplace_back();
        } else {
            slot = freeSlots.back();
            freeSlots.pop_back();
        }
        Slot &s = slotTable.at(slot);
        if (++s.generation == 0) // 0 names nothing
            s.generation = 1;
        s.entry = entries.size();
        id = static_cast<std::uint64_t>(s.generation) << 32U | slot;
        Entry entry;
        entry.id = id;
        entry.key = keyFor(id);
        entry.object = std::move(object);
        entries.push_back(std::move(entry));
    }
    // Read once now, on the thread, so the tree has values before the first pump.
    readObject(id);
    return PortObjectId(id);
}

void PortState::remove(PortObjectId id)
{
    PortObject gone; // destroyed here, outside the lock, before remove() returns
    {
        const std::scoped_lock lock(mutex);
        const auto at = find(id.m_value);
        if (!at)
            return;
        gone = std::move(entries.at(*at).object);
        const bool seen = entries.at(*at).seen;
        entries.erase(entries.begin() + static_cast<std::ptrdiff_t>(*at));
        // The objects after it moved up one: their slotTable say so (the indirection).
        for (std::size_t i = *at; i < entries.size(); ++i)
            slotTable.at(entries.at(i).id & 0xffffffffU).entry = i;
        const auto slot = static_cast<std::uint32_t>(id.m_value & 0xffffffffU);
        slotTable.at(slot).entry.reset();
        // A stand-in made for it may still hold its key until the next walk.
        (seen ? resting : freeSlots).push_back(slot);
    }
}

std::vector<PortState::Shown> PortState::shown()
{
    const std::scoped_lock lock(mutex);
    // A walk is about to give the objects there are: what rested since the last is free.
    freeSlots.insert(freeSlots.end(), resting.begin(), resting.end());
    resting.clear();
    std::vector<Shown> out;
    out.reserve(entries.size());
    for (Entry &e : entries) {
        e.seen = true;
        out.push_back({ e.key, e.object.className, e.object.name });
    }
    return out;
}

std::optional<std::uint64_t> PortState::idOfKey(quintptr key)
{
    const std::scoped_lock lock(mutex);
    for (const Entry &e : entries) {
        if (e.key == key)
            return e.id;
    }
    return std::nullopt;
}

std::vector<std::uint64_t> PortState::ids()
{
    const std::scoped_lock lock(mutex);
    std::vector<std::uint64_t> out;
    out.reserve(entries.size());
    for (const Entry &e : entries)
        out.push_back(e.id);
    return out;
}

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
    // Nothing that a request throws reaches the thread's own loop (design 0102); the
    // application's functions are caught where they are called, with their message.
    for (const Request &r : taken) {
        if (!r.run)
            continue;
        // What begin() notes lasts for this run only; a run may pump again, inside.
        std::shared_ptr<const PortRequestState> outer;
        {
            const std::scoped_lock lock(mutex);
            outer = current;
        }
        (void)guarded(r.run);
        const std::scoped_lock lock(mutex);
        current = std::move(outer);
    }
}

bool PortState::begin(const std::shared_ptr<PortRequestState> &request)
{
    if (!request->start())
        return false;
    const std::scoped_lock lock(mutex);
    current = request;
    return true;
}

std::shared_ptr<const PortRequestState> PortState::running()
{
    const std::scoped_lock lock(mutex);
    return current;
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

std::vector<std::pair<std::string, Values>> PortState::readAll()
{
    std::vector<std::pair<std::string, Values>> out;
    for (const std::uint64_t id : ids()) {
        if (!readObject(id))
            continue; // removed meanwhile
        const std::scoped_lock lock(mutex);
        if (const auto at = find(id))
            out.emplace_back(entries.at(*at).object.name, entries.at(*at).cache);
    }
    return out;
}

bool PortState::readObject(std::uint64_t id)
{
    std::function<Values()> read;
    {
        const std::scoped_lock lock(mutex);
        const auto at = find(id);
        if (!at)
            return false;
        read = entries.at(*at).object.read;
    }
    // On this thread, between the application's own calls: removal can't happen meanwhile.
    Values values;
    if (read) {
        if (const auto error = guarded([&] { values = read(); }))
            values = Values{ { "readError", *error } };
    }
    read = nullptr; // the copy goes before the object could be removed
    const std::scoped_lock lock(mutex);
    if (const auto at = find(id))
        entries.at(*at).cache = std::move(values);
    return true;
}

bool PortState::writeObject(std::uint64_t id, const std::string &valueName, const Value &value,
                            std::string *error)
{
    std::function<bool(const std::string &, const Value &)> write;
    {
        const std::scoped_lock lock(mutex);
        if (const auto at = find(id))
            write = entries.at(*at).object.write;
    }
    if (!write)
        return false;
    bool written = false;
    if (const auto thrown = guarded([&] { written = write(valueName, value); })) {
        *error = *thrown;
        return false;
    }
    return written;
}

namespace {

/// @brief What @p kind takes, as a signature shows it: "whole", or "\"sand\" | \"water\"".
std::string kindText(const PortKind &kind)
{
    switch (kind.type) {
    case PortKind::Type::Any:
        break;
    case PortKind::Type::Whole:
        return "whole";
    case PortKind::Type::Number:
        return "number";
    case PortKind::Type::Text:
        return "text";
    case PortKind::Type::Flag:
        return "flag";
    case PortKind::Type::List:
        return "list";
    case PortKind::Type::Record:
        return "record";
    case PortKind::Type::OneOf: {
        std::string out;
        for (std::size_t i = 0; i < kind.names.size(); ++i)
            out += (i == 0 ? "\"" : " | \"") + kind.names.at(i) + '"';
        return out;
    }
    }
    return { };
}

/// @brief @p m as "name(argument, ...)", each argument with its kind if it has one
///        ("radius: whole", design 0192).
std::string signatureOf(const PortMethod &m)
{
    std::string out = m.name + '(';
    for (std::size_t i = 0; i < m.arguments.size(); ++i) {
        const std::string &name = m.arguments.at(i);
        out += (i == 0 ? "" : ", ") + name;
        if (const auto kind = m.kinds.find(name); kind != m.kinds.end()) {
            if (const std::string text = kindText(kind->second); !text.empty())
                out += ": " + text;
        }
    }
    return out + ')';
}

/// @brief What a value of kind @p type is called in a refusal.
std::string kindName(const PortKind &kind)
{
    switch (kind.type) {
    case PortKind::Type::Any:
        return "a bool, a number, a string or null";
    case PortKind::Type::Whole:
        return "a whole number";
    case PortKind::Type::Number:
        return "a number";
    case PortKind::Type::Text:
        return "a string";
    case PortKind::Type::Flag:
        return "true or false";
    case PortKind::Type::OneOf:
        return "one of " + kindText(kind);
    case PortKind::Type::List:
        return "a list";
    case PortKind::Type::Record:
        return "a record";
    }
    return { };
}

/// @brief @p value as @p kind takes it: a whole number given as 3.0 as 3, a whole number
///        given for a number as a double; std::nullopt if it isn't of that kind (design 0192).
std::optional<Value> ofKind(const Value &value, const PortKind &kind)
{
    const Value::Variant &v = value.variant();
    const bool plain = !value.isList() && !value.isRecord();
    switch (kind.type) {
    case PortKind::Type::Any:
        return plain ? std::optional<Value>(value) : std::nullopt;
    case PortKind::Type::Whole:
        if (std::holds_alternative<std::int64_t>(v))
            return value;
        if (const auto *d = std::get_if<double>(&v);
            d && std::isfinite(*d) && std::trunc(*d) == *d && std::fabs(*d) < 9.0e18) {
            return Value(static_cast<std::int64_t>(*d));
        }
        return std::nullopt;
    case PortKind::Type::Number:
        if (const auto *i = std::get_if<std::int64_t>(&v))
            return Value(static_cast<double>(*i));
        return std::holds_alternative<double>(v) ? std::optional<Value>(value) : std::nullopt;
    case PortKind::Type::Text:
        return plain && std::holds_alternative<std::string>(v) ? std::optional<Value>(value)
                                                               : std::nullopt;
    case PortKind::Type::Flag:
        return std::holds_alternative<bool>(v) ? std::optional<Value>(value) : std::nullopt;
    case PortKind::Type::OneOf: {
        const auto *s = std::get_if<std::string>(&v);
        if (!plain || !s || std::find(kind.names.begin(), kind.names.end(), *s) == kind.names.end())
            return std::nullopt;
        return value;
    }
    case PortKind::Type::List:
        return value.isList() ? std::optional<Value>(value) : std::nullopt;
    case PortKind::Type::Record:
        return value.isRecord() ? std::optional<Value>(value) : std::nullopt;
    }
    return std::nullopt;
}

/// @brief @p named checked against @p m's kinds, and converted where a kind says how; an
///        argument without one takes anything but a list or a record. Empty if they fit,
///        else why not: "spawn_circle's 'radius' takes a whole number" (design 0192).
std::string wrongKinds(const PortMethod &m, Values *named)
{
    for (auto &[name, value] : *named) {
        const auto given = m.kinds.find(name);
        const PortKind kind = given == m.kinds.end() ? PortKind() : given->second;
        auto fits = ofKind(value, kind);
        if (!fits)
            return m.name + "'s '" + name + "' takes " + kindName(kind);
        value = std::move(*fits);
    }
    return { };
}

/// @brief What is wrong with the names @p given for method @p m: "spawn_circle takes x, y:
///        'y' is missing, 'z' isn't one"; empty if they are exactly its arguments (design
///        0164).
std::string wrongNames(const PortMethod &m, const Values &given)
{
    std::vector<std::string> problems;
    for (const std::string &name : m.arguments) {
        if (given.count(name) == 0)
            problems.push_back('\'' + name + "' is missing");
    }
    for (const auto &entry : given) {
        if (std::find(m.arguments.begin(), m.arguments.end(), entry.first) == m.arguments.end())
            problems.push_back('\'' + entry.first + "' isn't one");
    }
    if (problems.empty())
        return { };
    std::string out = m.name + " takes ";
    if (m.arguments.empty())
        out += "no arguments";
    for (std::size_t i = 0; i < m.arguments.size(); ++i)
        out += (i == 0 ? "" : ", ") + m.arguments.at(i);
    out += ": ";
    for (std::size_t i = 0; i < problems.size(); ++i)
        out += (i == 0 ? "" : ", ") + problems.at(i);
    return out;
}

/// @brief Whether @p m takes exactly the names @p given, in any order.
bool takesNames(const PortMethod &m, const Values &given)
{
    return m.arguments.size() == given.size()
            && std::all_of(m.arguments.begin(), m.arguments.end(),
                           [&](const std::string &name) { return given.count(name) != 0; });
}

/// @brief Whether @p a and @p b take the same names, in any order, so that neither names nor
///        a count can tell them apart (design 0177).
bool sameNames(const PortMethod &a, const PortMethod &b)
{
    return a.arguments.size() == b.arguments.size()
            && std::is_permutation(a.arguments.begin(), a.arguments.end(), b.arguments.begin());
}

/// @brief @p items joined with ", ".
std::string joined(const std::vector<std::string> &items)
{
    std::string out;
    for (std::size_t i = 0; i < items.size(); ++i)
        out += (i == 0 ? "" : ", ") + items.at(i);
    return out;
}

/// @brief Of @p overloads, those that fit the names @p byName gives, or, without it, the
///        count of @p arguments (design 0177).
std::vector<const PortMethod *> fitting(const std::vector<PortMethod> &overloads,
                                        const std::optional<Values> &byName, std::size_t arguments)
{
    std::vector<const PortMethod *> out;
    for (const PortMethod &m : overloads) {
        if (byName ? takesNames(m, *byName) : m.arguments.size() == arguments)
            out.push_back(&m);
    }
    return out;
}

/// @brief Why none of @p overloads, more than one, fits what was given (design 0177).
std::string noOverload(const std::string &method, const std::vector<PortMethod> &overloads,
                       const std::optional<Values> &byName, std::size_t arguments)
{
    std::string takes;
    if (byName) {
        std::vector<std::string> names;
        names.reserve(byName->size());
        for (const auto &entry : *byName)
            names.push_back(entry.first);
        takes = names.empty() ? "no arguments" : joined(names);
    } else {
        takes = std::to_string(arguments) + " argument(s)";
    }
    std::vector<std::string> candidates;
    candidates.reserve(overloads.size());
    for (const PortMethod &m : overloads)
        candidates.push_back(signatureOf(m));
    return "No overload of '" + method + "' takes " + takes + ". Candidates: " + joined(candidates);
}

/// @brief Why the @p fit, more than one, can't be told apart (design 0177).
std::string ambiguous(const std::string &method, const std::vector<const PortMethod *> &fit)
{
    if (sameNames(*fit.at(0), *fit.at(1)))
        return '\'' + method + "' is ambiguous: two methods are " + signatureOf(*fit.at(0));
    std::string listed;
    for (std::size_t i = 0; i < fit.size(); ++i) {
        if (i > 0)
            listed += i + 1 == fit.size() ? " and " : ", ";
        listed += signatureOf(*fit.at(i));
    }
    return '\'' + method + "' is ambiguous: " + listed + " take "
            + std::to_string(fit.at(0)->arguments.size()) + " argument(s); give them by name";
}

} // namespace

PortState::Invoked PortState::invokeObject(std::uint64_t id, const std::string &method,
                                           const std::vector<Value> &arguments,
                                           const std::optional<Values> &byName)
{
    Invoked out;
    std::vector<PortMethod> overloads; // of the name: copies, called without the lock
    {
        const std::scoped_lock lock(mutex);
        const auto at = find(id);
        if (!at)
            return out; // Removed
        for (const PortMethod &m : entries.at(*at).object.methods) {
            out.signatures.push_back(signatureOf(m));
            if (m.name == method)
                overloads.push_back(m);
        }
    }
    if (overloads.empty()) {
        out.outcome = Invoked::Outcome::NoMethod;
        return out;
    }
    // Methods of one name are overloads, chosen by the names or the count given (design
    // 0177). With one, its own errors say more: which name is missing.
    const std::vector<const PortMethod *> fit = fitting(overloads, byName, arguments.size());
    if (fit.size() > 1) {
        out.outcome = Invoked::Outcome::Ambiguous;
        out.error = ambiguous(method, fit);
        return out;
    }
    if (fit.empty() && overloads.size() > 1) {
        out.outcome = Invoked::Outcome::NoOverload;
        out.error = noOverload(method, overloads, byName, arguments.size());
        return out;
    }
    const PortMethod *found = fit.empty() ? &overloads.front() : fit.front();
    Values named;
    if (byName) {
        out.error = wrongNames(*found, *byName);
        if (!out.error.empty()) {
            out.outcome = Invoked::Outcome::WrongNames;
            return out;
        }
        named = *byName;
    } else {
        if (found->arguments.size() != arguments.size()) {
            out.outcome = Invoked::Outcome::WrongCount;
            return out;
        }
        for (std::size_t i = 0; i < arguments.size(); ++i)
            named[found->arguments.at(i)] = arguments.at(i);
    }
    // Before the call, without it (design 0192).
    out.error = wrongKinds(*found, &named);
    if (!out.error.empty()) {
        out.outcome = Invoked::Outcome::WrongKind;
        return out;
    }
    if (!found->call && !found->callForValues && !found->callForRows) {
        out.outcome = Invoked::Outcome::Called;
        return out;
    }
    // callForRows, then callForValues, then call, if a method sets more than one (designs
    // 0160, 0192). Timed around the call alone, on the port's thread (design 0178).
    const auto started = std::chrono::steady_clock::now();
    const auto thrown = guarded([&] {
        if (found->callForRows) {
            out.rows = found->callForRows(named);
        } else if (found->callForValues) {
            out.results = found->callForValues(named);
        } else {
            out.result = found->call(named);
        }
    });
    out.durationMs =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started)
                    .count();
    if (thrown) {
        out.outcome = Invoked::Outcome::Threw;
        out.error = *thrown;
        return out;
    }
    out.outcome = Invoked::Outcome::Called;
    return out;
}

std::vector<std::string> PortState::methodSignatures(std::uint64_t id)
{
    const std::scoped_lock lock(mutex);
    std::vector<std::string> out;
    if (const auto at = find(id)) {
        for (const PortMethod &m : entries.at(*at).object.methods)
            out.push_back(signatureOf(m));
    }
    return out;
}

std::vector<std::string> PortState::methodLines(std::uint64_t id)
{
    const std::scoped_lock lock(mutex);
    std::vector<std::string> out;
    if (const auto at = find(id)) {
        for (const PortMethod &m : entries.at(*at).object.methods) {
            std::string line = signatureOf(m);
            if (m.readOnly)
                line += " (reads only)"; // design 0192
            if (!m.description.empty())
                line += ": " + m.description;
            // What its arguments are, where it says (design 0192).
            std::string arguments;
            for (const std::string &argument : m.arguments) {
                const auto kind = m.kinds.find(argument);
                if (kind == m.kinds.end() || kind->second.description.empty())
                    continue;
                arguments += (arguments.empty() ? "" : "; ") + argument + ": "
                        + kind->second.description;
            }
            if (!arguments.empty())
                line += " (" + arguments + ')';
            out.push_back(std::move(line));
        }
    }
    return out;
}

std::string PortState::description(std::uint64_t id)
{
    const std::scoped_lock lock(mutex);
    const auto at = find(id);
    return at ? entries.at(*at).object.description : std::string();
}

std::optional<std::vector<std::string>> PortState::settable(std::uint64_t id)
{
    const std::scoped_lock lock(mutex);
    const auto at = find(id);
    if (!at || !entries.at(*at).object.write)
        return std::vector<std::string>{ };
    const std::vector<std::string> &names = entries.at(*at).object.settable;
    if (names.empty())
        return std::nullopt;
    return names;
}

PortState::RowsRead PortState::readRows(std::uint64_t id, int first, int count)
{
    RowsRead out;
    std::function<std::optional<PortRows>(int, int)> rows;
    {
        const std::scoped_lock lock(mutex);
        const auto at = find(id);
        if (!at)
            return out; // Removed
        rows = entries.at(*at).object.rows;
    }
    if (!rows) {
        out.outcome = RowsRead::Outcome::NoRows;
        return out;
    }
    if (const auto thrown = guarded([&] { out.rows = rows(first, count); })) {
        out.outcome = RowsRead::Outcome::Threw;
        out.error = *thrown;
        return out;
    }
    out.outcome = RowsRead::Outcome::Read;
    return out;
}

bool PortState::hasRows(std::uint64_t id)
{
    const std::scoped_lock lock(mutex);
    const auto at = find(id);
    return at && static_cast<bool>(entries.at(*at).object.rows);
}

Values PortState::cachedValues(std::uint64_t id)
{
    const std::scoped_lock lock(mutex);
    const auto at = find(id);
    return at ? entries.at(*at).cache : Values();
}

SurfaceId PortState::addSurface(Surface surface)
{
    const bool takesGamepads = surface.gamepads > 0 && surface.input;
    std::uint64_t id = 0;
    {
        const std::scoped_lock lock(mutex);
        id = ++lastSurfaceId;
        const auto same = std::find_if(surfaces.begin(), surfaces.end(),
                                       [&](const Surface &s) { return s.name == surface.name; });
        if (same != surfaces.end()) {
            std::swap(*same, surface); // the old one is destroyed below, outside the lock
            // The old one's id names nothing now (design 0192).
            surfaceIds.at(static_cast<std::size_t>(same - surfaces.begin())) = id;
        } else {
            surfaces.push_back(std::move(surface));
            surfaceIds.push_back(id);
        }
    }
    portHasSurface(takesGamepads);
    return SurfaceId(id);
}

void PortState::removeSurface(const std::string &surfaceName)
{
    Surface removed; // destroyed outside the lock: its captures' destructors may take locks
    const std::scoped_lock lock(mutex);
    const auto at = std::find_if(surfaces.begin(), surfaces.end(),
                                 [&](const Surface &s) { return s.name == surfaceName; });
    if (at == surfaces.end())
        return;
    removed = std::move(*at);
    surfaceIds.erase(surfaceIds.begin() + (at - surfaces.begin()));
    surfaces.erase(at);
}

void PortState::removeSurface(SurfaceId id)
{
    Surface removed; // destroyed outside the lock, as above
    const std::scoped_lock lock(mutex);
    const auto at = std::find(surfaceIds.begin(), surfaceIds.end(), id.m_value);
    if (id.m_value == 0 || at == surfaceIds.end())
        return;
    const auto index = at - surfaceIds.begin();
    removed = std::move(surfaces.at(static_cast<std::size_t>(index)));
    surfaces.erase(surfaces.begin() + index);
    surfaceIds.erase(at);
}

std::vector<std::string> PortState::surfaceNames()
{
    const std::scoped_lock lock(mutex);
    std::vector<std::string> names;
    names.reserve(surfaces.size());
    for (const Surface &s : surfaces)
        names.push_back(s.name);
    return names;
}

std::vector<PortState::SurfaceInputs> PortState::surfaceInputs()
{
    const std::scoped_lock lock(mutex);
    std::vector<SurfaceInputs> out;
    out.reserve(surfaces.size());
    for (const Surface &s : surfaces)
        out.push_back({ s.name, static_cast<bool>(s.input), s.input ? s.gamepads : 0 });
    return out;
}

PortState::SurfaceCall PortState::withSurface(const std::string &surfaceName,
                                              const std::function<void(const Surface &)> &use)
{
    std::optional<Surface> copy; // its functions are called outside the lock
    {
        const std::scoped_lock lock(mutex);
        for (const Surface &s : surfaces) {
            if (s.name == surfaceName)
                copy = s;
        }
    }
    SurfaceCall out;
    if (!copy)
        return out;
    if (const auto thrown = guarded([&] { use(*copy); })) {
        out.outcome = SurfaceCall::Outcome::Threw;
        out.error = *thrown;
        return out;
    }
    out.outcome = SurfaceCall::Outcome::Called;
    return out;
}

PortState::SurfaceCall PortState::surfaceSize(const std::string &surfaceName, SurfaceSize &size)
{
    std::function<SurfaceSize()> read;
    {
        const std::scoped_lock lock(mutex);
        for (const Surface &s : surfaces) {
            if (s.name == surfaceName)
                read = s.size;
        }
    }
    SurfaceCall out;
    if (!read)
        return out;
    if (const auto thrown = guarded([&] { size = read(); })) {
        out.outcome = SurfaceCall::Outcome::Threw;
        out.error = *thrown;
        return out;
    }
    out.outcome = SurfaceCall::Outcome::Called;
    return out;
}

PortState::SurfaceCall PortState::deliver(const std::string &surfaceName, const InputEvent &event,
                                          bool &taken)
{
    std::function<bool(const InputEvent &)> input;
    {
        const std::scoped_lock lock(mutex);
        for (const Surface &s : surfaces) {
            if (s.name == surfaceName)
                input = s.input;
        }
    }
    SurfaceCall out;
    taken = false;
    if (!input)
        return out;
    // Before the call: an application may report it back from inside it (design 0183).
    noteDelivered(surfaceName, event);
    if (const auto thrown = guarded([&] { taken = input(event); })) {
        forgetDelivered(surfaceName, event);
        out.outcome = SurfaceCall::Outcome::Threw;
        out.error = *thrown;
        return out;
    }
    if (!taken)
        forgetDelivered(surfaceName, event);
    out.outcome = SurfaceCall::Outcome::Called;
    return out;
}

void PortState::callHandover(const PortHandover &turn)
{
    std::function<void(const PortHandover &)> call;
    {
        const std::scoped_lock lock(mutex);
        call = handover;
    }
    if (call)
        (void)guarded([&] { call(turn); });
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
              {
                  const std::scoped_lock lock(self->mutex);
                  self->refreshQueued = false;
              }
              for (const std::uint64_t id : self->ids())
                  self->readObject(id);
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

std::optional<std::pair<std::shared_ptr<PortState>, std::uint64_t>>
portObjectOf(const QObject *object)
{
    const auto key = ObjectTree::standInKey(object);
    const QObject *owner = ObjectTree::standInParent(object);
    if (!key || !owner || ObjectTree::standInClasses(owner).value(0) != portClass())
        return std::nullopt;
    const auto ownerKey = ObjectTree::standInKey(owner);
    for (const auto &port : livePorts()) {
        if (!ownerKey || keyOf(port.get()) != *ownerKey)
            continue;
        // A removed object's stand-in still names its port: its id, which names nothing
        // now, makes the request fail as "removed".
        const auto id = port->idOfKey(*key);
        return std::make_pair(port, id.value_or(0));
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
    // A port's object: its methods and rows, for object_inspect (design 0102).
    ObjectTree::addInspectProvider(QStringLiteral("sonde.threads"), [](const QObject *o) {
        QStringList lines;
        const auto portObject = portObjectOf(o);
        if (!portObject)
            return lines;
        const auto &[port, id] = *portObject;
        if (const std::string about = port->description(id); !about.empty())
            lines << QStringLiteral("description: ") + QString::fromStdString(about);
        // One a line: a method's arguments are parted by commas too (design 0164), and its
        // description follows them (design 0181).
        const std::vector<std::string> methods = port->methodLines(id);
        if (!methods.empty())
            lines << QStringLiteral("methods (object_invoke):");
        for (const std::string &method : methods)
            lines << QStringLiteral("  ") + QString::fromStdString(method);
        if (port->hasRows(id))
            lines << QStringLiteral("rows: a table, read with model_read");
        return lines;
    });
}

QVariant toVariant(const Value &value)
{
    // A list or a record as Qt's own, which the tools show as JSON (design 0192).
    if (const auto *list = value.list()) {
        QVariantList out;
        out.reserve(static_cast<qsizetype>(list->size()));
        for (const Value &item : *list)
            out.append(toVariant(item));
        return out;
    }
    if (const auto *record = value.record())
        return toVariantMap(*record);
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
    case QMetaType::Nullptr:
        return Value();
    case QMetaType::QVariantList: {
        std::vector<Value> items;
        for (const QVariant &item : variant.toList()) {
            auto v = fromVariant(item);
            if (!v)
                return std::nullopt;
            items.push_back(std::move(*v));
        }
        return Value(std::move(items));
    }
    case QMetaType::QVariantMap: {
        Values record;
        const QVariantMap map = variant.toMap();
        for (auto it = map.begin(); it != map.end(); ++it) {
            auto v = fromVariant(it.value());
            if (!v)
                return std::nullopt;
            record.emplace(it.key().toStdString(), std::move(*v));
        }
        return Value(std::move(record));
    }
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

// --- Value, PortKind (design 0192) ----------------------------------------------------------

Value::Value(std::vector<Value> list)
    : m_list(std::make_shared<const std::vector<Value>>(std::move(list)))
{
}

Value::Value(std::map<std::string, Value> record)
    : m_record(std::make_shared<const std::map<std::string, Value>>(std::move(record)))
{
}

namespace {

/// @brief A kind of @p type, described by @p description.
PortKind kindOf(PortKind::Type type, std::string description)
{
    PortKind kind;
    kind.type = type;
    kind.description = std::move(description);
    return kind;
}

} // namespace

PortKind PortKind::whole(std::string description)
{
    return kindOf(Type::Whole, std::move(description));
}

PortKind PortKind::number(std::string description)
{
    return kindOf(Type::Number, std::move(description));
}

PortKind PortKind::text(std::string description)
{
    return kindOf(Type::Text, std::move(description));
}

PortKind PortKind::flag(std::string description)
{
    return kindOf(Type::Flag, std::move(description));
}

PortKind PortKind::oneOf(std::vector<std::string> names, std::string description)
{
    PortKind kind = kindOf(Type::OneOf, std::move(description));
    kind.names = std::move(names);
    return kind;
}

PortKind PortKind::list(std::string description)
{
    return kindOf(Type::List, std::move(description));
}

PortKind PortKind::record(std::string description)
{
    return kindOf(Type::Record, std::move(description));
}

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
    Detail::portEnding(d);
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

PortObjectId ThreadPort::addObject(PortObject object)
{
    // Two methods that neither names nor a count tell apart: object_invoke refuses them, and
    // says so at the call; this says so now, where the mistake is (design 0177).
    const std::vector<PortMethod> &methods = object.methods;
    for (std::size_t i = 0; i < methods.size(); ++i) {
        for (std::size_t j = i + 1; j < methods.size(); ++j) {
            if (methods.at(i).name == methods.at(j).name
                && Detail::sameNames(methods.at(i), methods.at(j))) {
                qWarning("Sonde: port object '%s' has two methods %s: object_invoke refuses them",
                         object.name.c_str(), Detail::signatureOf(methods.at(i)).c_str());
            }
        }
    }
    return d->add(std::move(object));
}

void ThreadPort::removeObject(PortObjectId id)
{
    d->remove(id);
}

SurfaceId ThreadPort::addSurface(Surface surface)
{
    return d->addSurface(std::move(surface));
}

void ThreadPort::removeSurface(const std::string &name)
{
    d->removeSurface(name);
}

void ThreadPort::removeSurface(SurfaceId id)
{
    d->removeSurface(id);
}

void ThreadPort::pump()
{
    d->pump();
}

void ThreadPort::reportInput(const std::string &surface, const InputEvent &event)
{
    if (!Detail::surfaceRecordingOn())
        return;
    (void)d->withSurface(surface, [&event](const Surface &s) { Detail::noteUserInput(s, event); });
}

void ThreadPort::setHandover(std::function<void(const PortHandover &)> handover)
{
    const bool set = static_cast<bool>(handover);
    {
        const std::scoped_lock lock(d->mutex);
        d->handover.swap(handover);
    }
    // The one it replaces goes outside the lock.
    handover = nullptr;
    if (set) {
        Detail::portHasHandover(d);
    } else {
        Detail::portStoppedTurns(d);
    }
}

void ThreadPort::handBack(const std::string &reply)
{
    Detail::portHandedBack(d, reply);
}

bool ThreadPort::takeControl()
{
    return Detail::portTakesControl(d);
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
