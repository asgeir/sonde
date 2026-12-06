#pragma once

/// @file stalleventsource_p.h
/// @brief Private: StallEventSource's private part, which the server reaches to switch its
///        stack samples on and off (design 0016).

#include <sonde/stalleventsource.h>

#include "latecalls_p.h"
#include "stacksampler_p.h"

#include <QtCore/QElapsedTimer>
#include <QtCore/QList>
#include <QtCore/QTimer>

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

    /// @brief Starts sampling this source's thread during stalls; call it on that thread.
    ///        Returns why it can't, or an empty string.
    QString startSampling();
    /// @brief Stops sampling; the stalls waiting for their samples get what was taken.
    void stopSampling();

    /// @brief A stall to report, in the order the stalls ended.
    struct PendingStall
    {
        qint64 began = 0; ///< The key of its samples in the sampler.
        bool background = false; ///< The application was in the background.
        QString message; ///< The event's message, before the samples.
        QJsonObject data; ///< The event's data, before the samples.
        /// @brief Its samples, once taken from the sampler (or none to take).
        std::optional<Detail::StackSampler::Stall> stall;
    };
    /// @brief A stall that ended @p late (at this tick), to report with the samples the
    ///        sampler took of it (none without a sampler).
    PendingStall stallOf(std::chrono::milliseconds late) const;
    /// @brief The first stall to report, with its samples in its message and data; nothing
    ///        while a sample of it is still being named.
    std::optional<PendingStall> takeReady();
    /// @brief Stalls to report, in order: the first may wait for a sample still being named.
    QList<PendingStall> pending;

    std::chrono::milliseconds threshold{ 1 }; ///< Smallest stall reported.
    QTimer timer; ///< The 100 ms tick.
    QElapsedTimer since; ///< Time since the previous tick.
    std::function<bool()> inBackground; ///< Optional: whether the application is in the background.
    /// @brief Samples the stack during stalls while the server says so; shared with the
    ///        server's app_status and app_stall_arm, which may run on another thread.
    std::shared_ptr<Detail::StackSampler> sampler;
    /// @brief The logs of calls that servers answered during a stall and that finished
    ///        after (design 0058): the event that ends the stall reports them.
    std::vector<std::weak_ptr<Detail::LateCallLog>> lateCallLogs;
};

} // namespace Sonde
