#pragma once

/// @file maincalls_p.h
/// @brief Private: the calls whose handlers run on a server's thread, when each started and
///        returned, so that a stalls event can name the calls the thread was in (design
///        0116).

#include <QtCore/QJsonArray>
#include <QtCore/QJsonObject>
#include <QtCore/QList>
#include <QtCore/QString>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <memory>
#include <mutex>
#include <vector>

namespace Sonde::Detail {

/// @brief A server's calls on its own thread: those running, and the last that returned.
///        Thread-safe: noted on the server's thread, read by the stalls source on that
///        thread and on the stack sampler's.
class MainThreadCalls
{
public:
    /// @brief One call's handler, on the steady clock (ms).
    struct Call
    {
        QString what; ///< The tool's name, or "reading " and the URI.
        qint64 startedMs = 0; ///< When its handler started.
        qint64 endedMs = -1; ///< When it returned; -1 while it runs.
        std::uint64_t order = 0; ///< Order of starting, to break ties.
    };

    /// @brief Finished calls kept: more than a stall still being reported can overlap.
    static constexpr int kKept = 16;

    /// @brief Shortest overlap with a stall that names a finished call: one tick of the
    ///        stalls source, which is as finely as a stall's start is known.
    static constexpr qint64 kMinOverlapMs = 100;

    /// @brief The steady clock, in ms: the clock of every time here.
    static qint64 nowMs()
    {
        using namespace std::chrono;
        return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
    }

    /// @brief Notes a call while it lives: from construction to destruction.
    class Scope
    {
    public:
        /// @brief Notes @p what as started in @p calls, if any.
        Scope(const std::shared_ptr<MainThreadCalls> &calls, const QString &what)
            : m_calls(calls), m_order(calls ? calls->begin(what) : 0)
        {
        }
        ~Scope()
        {
            if (m_calls)
                m_calls->end(m_order);
        }
        Scope(const Scope &) = delete;
        Scope &operator=(const Scope &) = delete;
        Scope(Scope &&) = delete;
        Scope &operator=(Scope &&) = delete;

    private:
        std::shared_ptr<MainThreadCalls> m_calls; ///< Where it is noted.
        std::uint64_t m_order; ///< Its number there.
    };

    /// @brief Notes that @p what started now. @return Its number, for end().
    std::uint64_t begin(const QString &what)
    {
        const std::scoped_lock lock(m_mutex);
        m_running.push_back({ what, nowMs(), -1, ++m_count });
        return m_count;
    }

    /// @brief Notes that the call numbered @p order returned now.
    void end(std::uint64_t order)
    {
        const std::scoped_lock lock(m_mutex);
        const auto it = std::find_if(m_running.begin(), m_running.end(),
                                     [order](const Call &c) { return c.order == order; });
        if (it == m_running.end())
            return;
        Call call = *it;
        m_running.erase(it);
        call.endedMs = nowMs();
        if (m_finished.size() >= static_cast<std::size_t>(kKept))
            m_finished.erase(m_finished.begin());
        m_finished.push_back(call);
    }

    /// @brief The calls a stall from @p beganMs to @p endedMs was in, outermost (first
    ///        started) first: those still running that started before it ended, and those
    ///        that returned and overlap it by kMinOverlapMs, or by @p blockedMs when the
    ///        thread was blocked for less. The stall's window starts at the last tick seen,
    ///        so up to a tick of it may be idle.
    QList<Call> during(qint64 beganMs, qint64 endedMs, qint64 blockedMs) const
    {
        const qint64 least = std::max<qint64>(1, std::min(kMinOverlapMs, blockedMs));
        QList<Call> found;
        const std::scoped_lock lock(m_mutex);
        for (const Call &c : m_running) {
            if (c.startedMs < endedMs)
                found << c;
        }
        for (const Call &c : m_finished) {
            const qint64 overlap = std::min(c.endedMs, endedMs) - std::max(c.startedMs, beganMs);
            if (overlap >= least)
                found << c;
        }
        sortOutermostFirst(found);
        return found;
    }

    /// @brief The calls running now, outermost first.
    QList<Call> running() const
    {
        QList<Call> found;
        {
            const std::scoped_lock lock(m_mutex);
            found.reserve(static_cast<qsizetype>(m_running.size()));
            for (const Call &c : m_running)
                found << c;
        }
        sortOutermostFirst(found);
        return found;
    }

    /// @brief @p calls as the stalls event's "insideCalls" field, for a stall that began at
    ///        @p beganMs: each with startedMs from the stall's start, and ranMs once it
    ///        returned.
    static QJsonArray toJson(const QList<Call> &calls, qint64 beganMs)
    {
        QJsonArray out;
        for (const Call &c : calls) {
            QJsonObject o{ { QStringLiteral("call"), c.what },
                           { QStringLiteral("startedMs"), c.startedMs - beganMs } };
            if (c.endedMs >= 0)
                o.insert(QStringLiteral("ranMs"), c.endedMs - c.startedMs);
            out.append(o);
        }
        return out;
    }

    /// @brief @p calls in words, one line each, for the stalls event's message.
    static QString describe(const QList<Call> &calls, qint64 beganMs)
    {
        // Milliseconds under a second, where most calls are; seconds above.
        const auto span = [](qint64 ms) {
            return ms < 1000
                    ? QStringLiteral("%1 ms").arg(ms)
                    : QStringLiteral("%1 s").arg(static_cast<double>(ms) / 1000.0, 0, 'f', 1);
        };
        QString text;
        for (const Call &c : calls) {
            const qint64 offset = c.startedMs - beganMs;
            const QString when = offset < 0
                    ? QStringLiteral("started %1 before it").arg(span(-offset))
                    : QStringLiteral("started %1 into it").arg(span(offset));
            const QString ran = c.endedMs >= 0
                    ? QStringLiteral(", ran %1").arg(span(c.endedMs - c.startedMs))
                    : QStringLiteral(", still running");
            text += QStringLiteral("\nInside Sonde's `%1` call (%2%3).").arg(c.what, when, ran);
        }
        return text;
    }

private:
    /// @brief Sorts @p calls by when they started, then by number.
    static void sortOutermostFirst(QList<Call> &calls)
    {
        std::sort(calls.begin(), calls.end(), [](const Call &a, const Call &b) {
            return a.startedMs != b.startedMs ? a.startedMs < b.startedMs : a.order < b.order;
        });
    }

    mutable std::mutex m_mutex; ///< Guards the members below.
    std::vector<Call> m_running; ///< Started, not yet returned.
    std::vector<Call> m_finished; ///< The last kKept that returned, oldest first.
    std::uint64_t m_count = 0; ///< Calls started so far.
};

/// @brief The records a stalls source asks, one per server it was added to. Thread-safe:
///        added to on the source's thread, read there and on the stack sampler's thread.
class MainThreadCallRecords
{
public:
    /// @brief Adds @p calls, a server's record; held weakly, as the server may go first.
    void add(const std::shared_ptr<MainThreadCalls> &calls)
    {
        const std::scoped_lock lock(m_mutex);
        m_records.emplace_back(calls);
    }

    /// @brief MainThreadCalls::during() across every record, outermost first.
    QList<MainThreadCalls::Call> during(qint64 beganMs, qint64 endedMs, qint64 blockedMs) const
    {
        return collect(
                [=](const MainThreadCalls &r) { return r.during(beganMs, endedMs, blockedMs); });
    }

    /// @brief MainThreadCalls::running() across every record, outermost first.
    QList<MainThreadCalls::Call> running() const
    {
        return collect([](const MainThreadCalls &r) { return r.running(); });
    }

private:
    /// @brief @p take of each record still alive, sorted by start.
    template <typename Take>
    QList<MainThreadCalls::Call> collect(const Take &take) const
    {
        QList<MainThreadCalls::Call> all;
        const std::scoped_lock lock(m_mutex);
        for (const auto &weak : m_records) {
            if (const auto record = weak.lock())
                all += take(*record);
        }
        std::stable_sort(all.begin(), all.end(),
                         [](const auto &a, const auto &b) { return a.startedMs < b.startedMs; });
        return all;
    }

    mutable std::mutex m_mutex; ///< Guards m_records.
    std::vector<std::weak_ptr<MainThreadCalls>> m_records; ///< The servers' records.
};

} // namespace Sonde::Detail
