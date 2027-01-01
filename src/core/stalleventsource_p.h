#pragma once

/// @file stalleventsource_p.h
/// @brief Private: StallEventSource's private part, which the server reaches to switch its
///        stack samples on and off (design 0016).

#include <sonde/stalleventsource.h>

#include "latecalls_p.h"
#include "maincalls_p.h"
#include "stacksampler_p.h"

#include <QtCore/QElapsedTimer>
#include <QtCore/QList>
#include <QtCore/QTimer>

#include <cstdint>
#include <memory>
#include <vector>
#include <optional>

namespace Sonde {

/// @brief StallEventSource's private part.
class StallEventSourcePrivate
{
public:
    /// @brief The private part of @p source.
    static StallEventSourcePrivate *get(StallEventSource *source) { return source->d.get(); }

    /// @brief Starts sampling this source's thread during stalls, and the other threads once
    ///        per long stall if @p allThreads; call it on that thread. Returns why it can't,
    ///        or an empty string. Restarts a sampler started with other settings.
    QString startSampling(bool allThreads);
    /// @brief Stops sampling; the stalls waiting for their samples get what was taken.
    void stopSampling();

    /// @brief A stall to report, in the order the stalls ended.
    struct PendingStall
    {
        qint64 began = 0; ///< The key of its samples in the sampler.
        qint64 blockedMs = 0; ///< How late the tick came.
        qint64 beganSteadyMs = 0; ///< When it began, on MainThreadCalls' clock.
        qint64 endedSteadyMs = 0; ///< When it ended, on the same clock.
        bool background = false; ///< The application was in the background.
        bool frozen = false; ///< app_freeze caused it (design 0063).
        LogLevel level = LogLevel::Warning; ///< The event's level, once its samples are in.
        QString message; ///< The event's message: set with the samples.
        QJsonObject data; ///< The event's data, before the samples.
        /// @brief Its samples, once taken from the sampler (or none to take).
        std::optional<Detail::StackSampler::Stall> stall;
    };
    /// @brief An event to emit: its level, message and data.
    struct EventText
    {
        LogLevel level = LogLevel::Warning; ///< Its level.
        QString message; ///< Its message.
        QJsonObject data; ///< Its data.
    };
    /// @brief The event for a stall that has lasted, and still does (design 0061). Called on
    ///        the sampler thread.
    static EventText ongoingEvent(const Detail::StackSampler::Ongoing &o,
                                  const Detail::MainThreadCallRecords &records);
    /// @brief The message of @p event, a stall's, with its samples' stacks replaced by
    ///        @p instead, and the other threads' by how many there are (design 0149).
    static QString withoutStacks(const Event &event, const QString &instead);
    /// @brief The start of an ended stall's message, and its level, from what its samples
    ///        say it was (design 0080).
    static void describe(PendingStall &p, const Detail::StackSampler::Stall &stall);
    /// @brief A stall that ended @p late (at this tick), to report with the samples the
    ///        sampler took of it (none without a sampler). @p frozen: app_freeze caused it
    ///        (design 0063).
    PendingStall stallOf(std::chrono::milliseconds late, bool frozen) const;
    /// @brief The first stall to report, with its samples in its message and data; nothing
    ///        while a sample of it is still being named.
    std::optional<PendingStall> takeReady();
    /// @brief Stalls to report, in order: the first may wait for a sample still being named.
    QList<PendingStall> pending;

    /// @brief A stall that has ended and whose event isn't written yet (design 0189): what
    ///        is known of it before its samples are named.
    struct OwedStall
    {
        qint64 blockedMs = 0; ///< How late the tick came, or has been so far.
        qint64 beganSteadyMs = 0; ///< When it began, on MainThreadCalls' clock.
        qint64 endedSteadyMs = 0; ///< When it ended, on the same clock.
        QString inside; ///< "\nInside Sonde's ... call" lines, as the event will have them.
    };
    /// @brief The stalls this source owes an event for (design 0189, D2): those pending, and
    ///        one whose late tick hasn't been handled yet. On the source's thread.
    QList<OwedStall> owed() const;

    StallEventSource *q = nullptr; ///< The source.
    std::chrono::milliseconds threshold{ 1 }; ///< Smallest stall reported.
    std::chrono::milliseconds ongoingAfter{ 2000 }; ///< Report a stall while it lasts after this.
    bool allThreads = true; ///< The sampler samples the other threads too.
    QTimer timer; ///< The 100 ms tick.
    QElapsedTimer since; ///< Time since the previous tick.
    std::uint64_t freezesSeen = 0; ///< mainThreadFreezes() at the previous tick.
    std::function<bool()> inBackground; ///< Optional: whether the application is in the background.
    /// @brief Samples the stack during stalls while the server says so; shared with the
    ///        server's app_status and app_stall_arm, which may run on another thread.
    std::shared_ptr<Detail::StackSampler> sampler;
    /// @brief The logs of calls that servers answered during a stall and that finished
    ///        after (design 0058): the event that ends the stall reports them.
    std::vector<std::weak_ptr<Detail::LateCallLog>> lateCallLogs;
    /// @brief The servers' calls on this thread (design 0116): an event names those a stall
    ///        was in. Shared with the sampler thread's ongoing events.
    std::shared_ptr<Detail::MainThreadCallRecords> callRecords =
            std::make_shared<Detail::MainThreadCallRecords>();
};

} // namespace Sonde
