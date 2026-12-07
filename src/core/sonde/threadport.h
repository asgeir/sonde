#pragma once

/// @file threadport.h
/// @brief Threads without an event loop (design 0062): a ThreadPort the thread pumps, and a
///        Snapshot it publishes. No Qt types, so code that doesn't use Qt can call it.

#include <sonde/sonde_core_export.h>

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <variant>

namespace Sonde {

namespace Detail {
class PortState;
class SnapshotState;
} // namespace Detail

/// @brief One value a thread shows: nothing, a bool, a 64-bit integer, a double or a string.
///
/// Constructed from any of those, and from the other integer types and C strings, without
/// the ambiguity a bare std::variant has with an int.
class SONDE_CORE_EXPORT Value
{
public:
    /// @brief What a Value holds.
    using Variant = std::variant<std::monostate, bool, std::int64_t, double, std::string>;

    /// @brief Nothing.
    Value() = default;
    /// @brief @p b.
    Value(bool b) : m_value(b) { } // NOLINT(*-explicit-constructor): a value, as written
    /// @brief @p i.
    Value(int i) : m_value(std::int64_t{ i }) { } // NOLINT(*-explicit-constructor)
    /// @brief @p i.
    Value(long i) : m_value(static_cast<std::int64_t>(i)) { } // NOLINT(*-explicit-constructor)
    /// @brief @p i.
    Value(long long i) : m_value(static_cast<std::int64_t>(i)) { } // NOLINT(*-explicit-constructor)
    /// @brief @p i.
    // NOLINTNEXTLINE(*-explicit-constructor)
    Value(unsigned int i) : m_value(static_cast<std::int64_t>(i)) { }
    /// @brief @p d.
    Value(double d) : m_value(d) { } // NOLINT(*-explicit-constructor)
    /// @brief @p f.
    Value(float f) : m_value(static_cast<double>(f)) { } // NOLINT(*-explicit-constructor)
    /// @brief @p s.
    Value(std::string s) : m_value(std::move(s)) { } // NOLINT(*-explicit-constructor)
    /// @brief @p s, or nothing for nullptr.
    Value(const char *s) // NOLINT(*-explicit-constructor)
    {
        if (s != nullptr)
            m_value = std::string(s);
    }

    /// @brief What it holds.
    const Variant &variant() const { return m_value; }

private:
    Variant m_value; ///< What it holds.
};

/// @brief Values by name.
using Values = std::map<std::string, Value>;

/// @brief Something a ThreadPort shows: its class, its name, and how to read and write its
///        values. Sonde calls read and write only inside ThreadPort::pump(), on the thread.
struct PortObject
{
    std::string className; ///< Its class, as the object tree shows it and specs match it.
    std::string name; ///< Its name (objectName).
    std::function<Values()> read; ///< Its values now.
    /// @brief Optional: sets value @p name; returns whether it could.
    std::function<bool(const std::string &name, const Value &value)> write;
};

/// @brief A way into a thread without an event loop (design 0062). Made on the thread, which
///        calls pump() at points where its state is consistent; Sonde's requests for its
///        objects run there. Goes with the thread: requests still waiting then fail.
///
/// A QObject that lives on this thread (a QThread whose run() makes the port) is reached
/// through it too, by object_inspect, object_set, object_invoke and signal_watch.
class SONDE_CORE_EXPORT ThreadPort
{
public:
    /// @brief A port for the calling thread, called @p name in the object tree.
    explicit ThreadPort(std::string name);
    /// @brief Ends it: its objects leave the tree, and waiting requests fail. If Sonde is
    ///        calling the wake function just then, it waits for that call to return, so
    ///        don't end a port while holding a lock the wake function takes.
    ~ThreadPort();
    ThreadPort(const ThreadPort &) = delete;
    ThreadPort &operator=(const ThreadPort &) = delete;

    /// @brief Sets how to wake the thread when it waits for work of its own: Sonde calls
    ///        @p wake, from another thread, after queuing a request, so that the thread
    ///        pumps. Keep it short, and safe from any thread. Once setWake() or the
    ///        destructor returns, the previous wake function is never called again, and it
    ///        and what it captured have been destroyed: each waits for a call of it
    ///        already running. So don't call either from the wake function, or while
    ///        holding a lock the previous wake function takes.
    void setWake(std::function<void()> wake);
    /// @brief Shows @p object, until the port ends.
    void addObject(PortObject object);
    /// @brief Runs the requests that have come in, on this thread. With none, one atomic
    ///        load. Call it only from the thread that made the port.
    void pump();

private:
    std::shared_ptr<Detail::PortState> d; ///< Shared with Sonde, which queues requests.
};

/// @brief State a thread that must never wait hands over (design 0062): a few values,
///        published as often as it likes, which Sonde shows with their age. Read-only.
class SONDE_CORE_EXPORT Snapshot
{
public:
    /// @brief A snapshot called @p name, of class @p className, in the object tree.
    Snapshot(std::string name, std::string className);
    /// @brief Ends it: it leaves the tree.
    ~Snapshot();
    Snapshot(const Snapshot &) = delete;
    Snapshot &operator=(const Snapshot &) = delete;

    /// @brief Hands over @p values. Never waits: if Sonde is reading the last ones at this
    ///        moment, these are dropped, and the next ones get through. Allocates nothing
    ///        beyond the values: in a real-time thread, publish numbers.
    void publish(Values values);

private:
    std::shared_ptr<Detail::SnapshotState> d; ///< Shared with Sonde, which reads it.
};

} // namespace Sonde
