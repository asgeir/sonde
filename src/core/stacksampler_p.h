#pragma once

/// @file stacksampler_p.h
/// @brief Private: Sonde::Detail::StackSampler, which samples a thread's stack while it is
///        stalled (design 0016).

#include "stackcapture_p.h"

#include <sonde/sonde_core_export.h>

#include <QtCore/QJsonArray>
#include <QtCore/QJsonObject>
#include <QtCore/QList>
#include <QtCore/QString>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>
#include <vector>

namespace Sonde::Detail {

/// @brief Samples the stack of the thread it is started on, from a thread of its own, while
///        that thread is stalled. Thread-safe: the watched thread ticks it and takes the
///        samples of a stall that ended; any thread may read the stall in progress or arm it.
///
/// The watched thread calls tick() at every turn of its event loop's timer (every
/// kTick). When no tick has come for kTick plus the threshold, the thread is stalled: the
/// sampler takes a sample, then one every interval, up to the cap.
class StackSampler
{
public:
    /// @brief How samples are taken.
    struct Settings
    {
        std::chrono::milliseconds threshold{ 250 }; ///< Stalled this long: take the first sample.
        std::chrono::milliseconds interval{ 1000 }; ///< Then one every interval.
        int maxSamples = 10; ///< At most this many per stall.
        /// @brief Stalled this long: report it while it lasts, with every thread's stack
        ///        (design 0061); 0: never.
        std::chrono::milliseconds ongoingAfter{ 2000 };
        bool allThreads = true; ///< Sample the other threads then too.
    };
    /// @brief The most other threads sampled once per stall (design 0061).
    static constexpr int kMaxThreads = 64;
    /// @brief How long each other thread is given.
    static constexpr std::chrono::milliseconds kThreadTimeout{ 50 };

    /// @brief The interval of the watched thread's ticks.
    static constexpr std::chrono::milliseconds kTick{ 100 };

    /// @brief Samples with @p settings by default (the threshold is the stall source's).
    explicit StackSampler(Settings settings);
    /// @brief Stops sampling.
    ~StackSampler();
    StackSampler(const StackSampler &) = delete;
    StackSampler &operator=(const StackSampler &) = delete;

    /// @brief Starts sampling the calling thread. Returns why it can't, or an empty string.
    QString start();
    /// @brief Stops sampling; returns once the sampler thread has ended.
    void stop();
    /// @brief Whether it is sampling.
    bool isRunning() const { return m_running.load(); }

    /// @brief The watched thread's tick: it is responsive now.
    void tick();

    /// @brief The samples of the stall that just ended, taken by the watched thread when it
    ///        reports the stall. Empty if none.
    struct Stall
    {
        /// @brief Each: "atMs" (into the stall) and "frames", and "idle" when the thread was
        ///        waiting in its event loop (design 0080). Consecutive samples with the same
        ///        frames are one, with "repeats" (how many) and "lastAtMs" (design 0085);
        ///        the frames one shares with the sample before are folded (design 0149).
        QJsonArray samples;
        QList<SampleKind> kinds; ///< What each entry of samples shows, in the same order.
        QJsonArray modules; ///< The modules the frames are in.
        /// @brief The other threads, sampled once while it lasted (design 0061): each "id",
        ///        "name", and "frames" and "idle", or "notSampled".
        QJsonArray threads;
        qint64 reportedAtMs = 0; ///< When it was reported while it lasted, into it; 0 if not.
        /// @brief Whether no sample was taken.
        bool isEmpty() const { return samples.isEmpty(); }
        /// @brief How many samples were taken, each repeat counted.
        qsizetype sampleCount() const
        {
            qsizetype count = 0;
            for (const auto &sample : samples)
                count += sample.toObject().value(QStringLiteral("repeats")).toInt(1);
            return count;
        }
    };
    /// @brief What a stall was, from its samples (design 0080).
    enum class StallKind {
        Block, ///< A sample shows the thread in code: something blocked it.
        Delay, ///< Every sample shows it waiting: the system held its timers back.
        Unknown, ///< No sample tells.
    };
    /// @brief What @p stall was. @p endedAtMs: when it ended, into it, for a stall that has
    ///        ended: a waiting sample in its last tick doesn't count, since the thread may
    ///        have been back in its event loop then. Nothing for a stall that still lasts.
    static StallKind kindOf(const Stall &stall, std::optional<qint64> endedAtMs);
    /// @brief Adds @p sample, which shows @p kind, to @p samples and @p kinds; or, when it
    ///        has the same frames as the last one, counts it there with "repeats" and
    ///        "lastAtMs" (design 0085).
    static void appendSample(QJsonArray &samples, QList<SampleKind> &kinds,
                             const QJsonObject &sample, SampleKind kind);

    /// @brief When the stall that just ended began: the tick before the last one (watched
    ///        thread only).
    qint64 endedStallBegan() const { return m_previousTickMs; }
    /// @brief The samples of the stall that began at @p began, which has ended; or nothing
    ///        yet, while a sample of it is taken but not yet named. Never waits.
    std::optional<Stall> takeStall(qint64 began);
    /// @brief The samples of the stall in progress, if the watched thread is stalled now.
    Stall currentStall() const;

    /// @brief Samples the stalls of the next @p duration with @p settings instead of the
    ///        defaults; a stall that began by then keeps them until it ends. Replaces an
    ///        earlier arming (design 0044). allThreads stays the default's; so does
    ///        ongoingAfter, if it is negative.
    void arm(Settings settings, std::chrono::milliseconds duration);
    /// @brief The threshold in effect for the stall that just ended: lower if it began while
    ///        armed with a lower one (watched thread only, after tick()).
    std::chrono::milliseconds effectiveThreshold() const;

    /// @brief A stall that has lasted ongoingAfter, and still does (design 0061).
    struct Ongoing
    {
        qint64 blockedMs = 0; ///< How long it has lasted.
        Stall stall; ///< Its samples so far, and the other threads.
    };
    /// @brief Called on the sampler thread, once per stall that lasts ongoingAfter, to
    ///        report it. Set it before start().
    void setOngoingHandler(std::function<void(const Ongoing &)> handler)
    {
        m_onOngoing = std::move(handler);
    }
    /// @brief Tests: how long naming the other threads' frames waits first, so a stall can
    ///        end while it is named (design 0172). Zero, the default, for none.
    static void setNamingDelayForTests(std::chrono::milliseconds delay);
    /// @brief Tests: how long naming a sample of the watched thread waits first, so a stall
    ///        can end while its sample is named (design 0189). Zero, the default, for none.
    SONDE_CORE_EXPORT static void setSampleNamingDelayForTests(std::chrono::milliseconds delay);
    /// @brief Tests: how many samples of a watched thread the samplers have begun, in this
    ///        process, so a test's stall can last until one is, however late the sampler runs.
    SONDE_CORE_EXPORT static quint64 capturesBegunForTests();

private:
    /// @brief The sampler thread.
    void run();
    /// @brief Whether the arming applies at @p now to the stall that began at @p began
    ///        (with m_mutex held).
    bool armedFor(qint64 now, qint64 began) const;
    /// @brief The settings in effect at @p now for the stall that began at @p began (with
    ///        m_mutex held).
    Settings settingsAt(qint64 now, qint64 began) const;
    /// @brief Milliseconds on a steady clock.
    static qint64 nowMs();
    /// @brief Every other thread, and one raw stack of each, or why it has none.
    struct CapturedThreads
    {
        QList<StackCapture::OtherThread> threads; ///< As StackCapture::otherThreads() gave.
        std::vector<std::pair<RawStack, QString>> stacks; ///< Each thread's stack, or why not.
    };
    /// @brief One raw stack of every other thread (sampler thread, while the watched thread
    ///        is stalled). nameOtherThreads() or releaseOtherThreads() must follow.
    static CapturedThreads captureOtherThreads();
    /// @brief The threads of @p captured, named, with their modules merged into @p modules;
    ///        releases them.
    static QJsonArray nameOtherThreads(CapturedThreads &captured, QJsonArray &modules);
    /// @brief Releases the threads of @p captured without naming them.
    static void releaseOtherThreads(CapturedThreads &captured);
    /// @brief Reports the stall that began at @p began, which has lasted ongoingAfter: takes
    ///        the other threads, and if the stall still lasts then, names them and calls the
    ///        handler (design 0172). Called with @p lock held; returns with it held.
    void reportOngoing(std::unique_lock<std::mutex> &lock, qint64 began, const Settings &settings);
    std::function<void(const Ongoing &)> m_onOngoing; ///< See setOngoingHandler().

    const Settings m_defaults; ///< Without arming.
    std::atomic<bool> m_running{ false }; ///< Between start() and stop().
    std::atomic<qint64> m_lastTickMs{ 0 }; ///< When the watched thread last ticked.
    qint64 m_previousTickMs = 0; ///< The tick before the last (watched thread only).

    mutable std::mutex m_mutex; ///< Guards everything below.
    std::condition_variable m_wake; ///< Wakes the sampler thread: stop, or armed.
    bool m_stopping = false; ///< stop() was called.
    bool m_armed = false; ///< arm() is in effect.
    Settings m_armedSettings; ///< The settings while armed.
    qint64 m_armedUntilMs = 0; ///< When the arming runs out.
    qint64 m_inFlight = 0; ///< The stall a sample is being taken of, until stored; 0 if none.
    /// @brief One stall's samples, by the tick it began after.
    struct Samples
    {
        QJsonArray samples; ///< As in Stall.
        QList<SampleKind> kinds; ///< As in Stall.
        QJsonArray modules; ///< As in Stall.
        QJsonArray lastFrames; ///< The last sample's frames, not folded.
        QJsonArray lastStack; ///< The same, with what is known below a cut (design 0149).
        qint64 lastSampleMs = 0; ///< When the last was taken.
        int attempts = 0; ///< Samples tried, including any that failed.
        QJsonArray threads; ///< As in Stall.
        qint64 reportedAtMs = 0; ///< As in Stall.
    };
    /// @brief Adds a sample of @p frames (named, not yet folded, indexing @p modules), taken
    ///        @p atMs into the stall, to @p stall: sorted, then folded (design 0080).
    static void addSample(Samples &stall, qint64 atMs, QJsonArray frames,
                          const QJsonArray &modules);
    /// @brief A copy of @p stall that shares no container with it, to hand out of the lock.
    static Stall copyOf(const Samples &stall);
    std::map<qint64, Samples> m_stalls; ///< At most the current stall and one ended.
    std::thread m_thread; ///< The sampler thread.
};

} // namespace Sonde::Detail
