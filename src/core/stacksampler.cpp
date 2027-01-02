/// @file stacksampler.cpp
/// @brief Private: Sonde::Detail::StackSampler (design 0016).

#include "stacksampler_p.h"

#include <limits>
#include <utility>
#include <vector>

namespace Sonde::Detail {

namespace {

/// @brief How long to wait for a sample (Linux: for the signal handler to run).
constexpr std::chrono::milliseconds kCaptureTimeout{ 200 };

/// @brief Adds @p modules of one sample to @p into, and renumbers @p frames to match.
void mergeModules(QJsonArray &into, const QJsonArray &modules, QJsonArray &frames)
{
    QList<int> map;
    for (const auto &m : modules) {
        const QString base = m.toObject().value(QStringLiteral("base")).toString();
        int index = -1;
        for (qsizetype i = 0; i < into.size(); ++i) {
            if (into.at(i).toObject().value(QStringLiteral("base")).toString() == base) {
                index = static_cast<int>(i);
                break;
            }
        }
        if (index < 0) {
            into.append(m);
            index = static_cast<int>(into.size() - 1);
        }
        map.append(index);
    }
    for (qsizetype i = 0; i < frames.size(); ++i) {
        QJsonObject f = frames.at(i).toObject();
        if (!f.contains(QStringLiteral("module")))
            continue;
        f.insert(QStringLiteral("module"), map.value(f.value(QStringLiteral("module")).toInt()));
        frames.replace(i, f);
    }
}

} // namespace

StackSampler::StackSampler(Settings settings) : m_defaults(settings) { }

StackSampler::~StackSampler()
{
    stop();
}

qint64 StackSampler::nowMs()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(
                   std::chrono::steady_clock::now().time_since_epoch())
            .count();
}

QString StackSampler::start()
{
    if (m_running.load())
        return { };
    if (const QString why = StackCapture::prepare(); !why.isEmpty())
        return why;
    {
        const std::scoped_lock lock(m_mutex);
        m_stopping = false;
        m_stalls.clear();
    }
    m_previousTickMs = nowMs();
    m_lastTickMs.store(m_previousTickMs);
    m_running.store(true);
    m_thread = std::thread([this] { run(); });
    return { };
}

void StackSampler::stop()
{
    if (!m_running.exchange(false))
        return;
    {
        const std::scoped_lock lock(m_mutex);
        m_stopping = true;
    }
    m_wake.notify_all();
    m_thread.join();
    StackCapture::release();
}

void StackSampler::tick()
{
    m_previousTickMs = m_lastTickMs.load();
    m_lastTickMs.store(nowMs());
}

bool StackSampler::armedFor(qint64 now, qint64 began) const
{
    // A stall that began while armed keeps the arming's settings until it ends (design 0044).
    return m_armed && (now <= m_armedUntilMs || began + kTick.count() <= m_armedUntilMs);
}

StackSampler::Settings StackSampler::settingsAt(qint64 now, qint64 began) const
{
    return armedFor(now, began) ? m_armedSettings : m_defaults;
}

std::chrono::milliseconds StackSampler::effectiveThreshold() const
{
    const std::scoped_lock lock(m_mutex);
    if (armedFor(nowMs(), m_previousTickMs))
        return qMin(m_defaults.threshold, m_armedSettings.threshold);
    return m_defaults.threshold;
}

void StackSampler::arm(Settings settings, std::chrono::milliseconds duration)
{
    {
        const std::scoped_lock lock(m_mutex);
        m_armed = true;
        m_armedSettings = settings;
        // The application's choice of threads holds while armed; so does when to report a
        // stall while it lasts, unless the arming gives its own (design 0061).
        m_armedSettings.allThreads = m_defaults.allThreads;
        if (settings.ongoingAfter < std::chrono::milliseconds::zero())
            m_armedSettings.ongoingAfter = m_defaults.ongoingAfter;
        m_armedUntilMs = nowMs() + duration.count();
    }
    m_wake.notify_all();
}

StackSampler::Stall StackSampler::copyOf(const Samples &stall)
{
    // New containers, element by element: a copy that shared the stall's would leave the
    // lock, and the sampler thread appends to the stall's in place once it sees them no
    // longer shared, a check that doesn't synchronise with the copy's release (TSan).
    const auto copy = [](const QJsonArray &from) {
        QJsonArray to;
        for (const auto &v : from)
            to.append(v);
        return to;
    };
    Stall out;
    out.samples = copy(stall.samples);
    out.kinds = QList<SampleKind>(stall.kinds.cbegin(), stall.kinds.cend());
    out.modules = copy(stall.modules);
    out.threads = copy(stall.threads);
    out.reportedAtMs = stall.reportedAtMs;
    return out;
}

std::optional<StackSampler::Stall> StackSampler::takeStall(qint64 began)
{
    const std::scoped_lock lock(m_mutex);
    // Naming a sample can take longer than the rest of a short stall (DbgHelp's first names
    // load PDBs): the stall is taken once its sample is stored, or given up.
    if (m_inFlight == began)
        return std::nullopt;
    Stall stall;
    const auto it = m_stalls.find(began);
    if (it != m_stalls.end())
        stall = copyOf(it->second);
    // Older stalls are over too.
    m_stalls.erase(m_stalls.begin(), m_stalls.upper_bound(began));
    return stall;
}

StackSampler::StallKind StackSampler::kindOf(const Stall &stall, std::optional<qint64> endedAtMs)
{
    bool waiting = false;
    for (qsizetype i = 0; i < stall.samples.size(); ++i) {
        switch (stall.kinds.value(i, SampleKind::Unknown)) {
        case SampleKind::Busy:
            return StallKind::Block;
        case SampleKind::Waiting: {
            // A block that ends goes back to the event loop just before the late tick, so a
            // waiting sample in the last tick may have been taken after it.
            const qint64 at =
                    stall.samples.at(i).toObject().value(QStringLiteral("atMs")).toInteger();
            if (!endedAtMs || at <= *endedAtMs - kTick.count())
                waiting = true;
            break;
        }
        case SampleKind::Unknown:
            break;
        }
    }
    return waiting ? StallKind::Delay : StallKind::Unknown;
}

StackSampler::Stall StackSampler::currentStall() const
{
    const qint64 began = m_lastTickMs.load();
    const std::scoped_lock lock(m_mutex);
    Stall stall;
    const auto it = m_stalls.find(began);
    if (it != m_stalls.end())
        stall = copyOf(it->second);
    return stall;
}

namespace {

/// @brief See StackSampler::setNamingDelayForTests().
std::atomic<qint64> &namingDelayForTests()
{
    static std::atomic<qint64> delay{ 0 };
    return delay;
}

/// @brief See StackSampler::setSampleNamingDelayForTests().
std::atomic<qint64> &sampleNamingDelayForTests()
{
    static std::atomic<qint64> delay{ 0 };
    return delay;
}

/// @brief See StackSampler::capturesBegunForTests().
std::atomic<quint64> &capturesBegun()
{
    static std::atomic<quint64> count{ 0 };
    return count;
}

/// @brief Waits as long as setSampleNamingDelayForTests() says, before a sample is named.
void delaySampleNamingForTests()
{
    if (const qint64 delay = sampleNamingDelayForTests().load(); delay > 0)
        std::this_thread::sleep_for(std::chrono::milliseconds(delay));
}

} // namespace

void StackSampler::setNamingDelayForTests(std::chrono::milliseconds delay)
{
    namingDelayForTests() = delay.count();
}

void StackSampler::setSampleNamingDelayForTests(std::chrono::milliseconds delay)
{
    sampleNamingDelayForTests() = delay.count();
}

quint64 StackSampler::capturesBegunForTests()
{
    return capturesBegun().load();
}

StackSampler::CapturedThreads StackSampler::captureOtherThreads()
{
    CapturedThreads captured;
    captured.threads = StackCapture::otherThreads(kMaxThreads);
    // Taken first, one thread at a time, then named: naming allocates and may take the
    // loader's locks, which a thread just sampled may hold.
    captured.stacks.resize(static_cast<std::size_t>(captured.threads.size()));
    for (qsizetype i = 0; i < captured.threads.size(); ++i) {
        auto &[stack, why] = captured.stacks.at(static_cast<std::size_t>(i));
        why = StackCapture::captureOther(captured.threads.at(i), stack, kThreadTimeout);
    }
    return captured;
}

void StackSampler::releaseOtherThreads(CapturedThreads &captured)
{
    StackCapture::release(captured.threads);
    captured = CapturedThreads();
}

QJsonArray StackSampler::nameOtherThreads(CapturedThreads &captured, QJsonArray &modules)
{
    if (captured.threads.isEmpty())
        return { };
    if (const qint64 delay = namingDelayForTests().load(); delay > 0)
        std::this_thread::sleep_for(std::chrono::milliseconds(delay));
    const QList<StackCapture::OtherThread> &threads = captured.threads;
    const auto &raw = captured.stacks;
    FrameNamer namer;
    QJsonArray out;
    for (qsizetype i = 0; i < threads.size(); ++i) {
        const auto &[stack, why] = raw.at(static_cast<std::size_t>(i));
        QJsonObject thread{ { QStringLiteral("id"), static_cast<qint64>(threads.at(i).id) },
                            { QStringLiteral("name"), threads.at(i).name } };
        if (!why.isEmpty()) {
            thread.insert(QStringLiteral("notSampled"), why);
            out.append(thread);
            continue;
        }
        QJsonArray frames = namer.frames(stack);
        mergeModules(modules, namer.modules(), frames);
        QString idle = idleIn(frames);
        if (idle.isEmpty() && waitsInLibraries(frames, modules))
            idle = QStringLiteral("waiting"); // design 0200
        if (!idle.isEmpty())
            thread.insert(QStringLiteral("idle"), idle);
        thread.insert(QStringLiteral("frames"),
                      foldLibraryFrames(frames, modules, TopFrames::WhereAndCalled));
        out.append(thread);
    }
    releaseOtherThreads(captured);
    return out;
}

void StackSampler::reportOngoing(std::unique_lock<std::mutex> &lock, qint64 began,
                                 const Settings &settings)
{
    // While this runs, the stall's ending waits for it (takeStall()), so the event that ends
    // it comes after this one.
    m_inFlight = began;
    m_stalls[began].reportedAtMs = -1; // being reported: not again
    lock.unlock();
    CapturedThreads captured;
    if (settings.allThreads)
        captured = captureOtherThreads();
    // Decided now, before naming, which can outlast the stall: the stacks are of this
    // moment, and the event that ends the stall waits for this one (design 0172).
    const qint64 now = nowMs();
    if (m_lastTickMs.load() != began) {
        releaseOtherThreads(captured);
        lock.lock();
        m_stalls[began].reportedAtMs = 0; // it ended first: its event says nothing of this
        m_inFlight = 0;
        return;
    }
    QJsonArray modules;
    const QJsonArray threads = nameOtherThreads(captured, modules);
    lock.lock();
    Samples &stall = m_stalls[began];
    // The threads' modules join the stall's, and their frames are renumbered to match.
    QJsonArray renumbered;
    for (const auto &v : threads) {
        QJsonObject thread = v.toObject();
        if (thread.contains(QStringLiteral("frames"))) {
            QJsonArray frames = thread.value(QStringLiteral("frames")).toArray();
            mergeModules(stall.modules, modules, frames);
            thread.insert(QStringLiteral("frames"), frames);
        }
        renumbered.append(thread);
    }
    stall.threads = std::move(renumbered);
    stall.reportedAtMs = qMax<qint64>(1, now - began - kTick.count());
    Ongoing ongoing;
    ongoing.blockedMs = stall.reportedAtMs;
    ongoing.stall = copyOf(stall);
    lock.unlock();
    if (m_onOngoing)
        m_onOngoing(ongoing);
    lock.lock();
    m_inFlight = 0;
}

void StackSampler::addSample(Samples &stall, qint64 atMs, QJsonArray frames,
                             const QJsonArray &modules)
{
    // Sorted before folding, which may fold the event loop's frame away (design 0080).
    const SampleKind kind = sampleKind(frames);
    QJsonObject sample{ { QStringLiteral("atMs"), atMs } };
    if (kind == SampleKind::Waiting)
        sample.insert(QStringLiteral("idle"), idleIn(frames));
    mergeModules(stall.modules, modules, frames);
    const QJsonObject last = stall.samples.last().toObject();
    QJsonArray folded;
    QJsonArray stack = frames;
    if (!last.isEmpty() && frames == stall.lastFrames) {
        folded = last.value(QStringLiteral("frames")).toArray(); // appendSample() counts it there
        stack = stall.lastStack;
    } else if (last.isEmpty() || kind == SampleKind::Waiting
               || last.contains(QStringLiteral("idle"))) {
        // A waiting sample's text is one line, so the next can't refer to its frames.
        folded = foldLibraryFrames(frames, stall.modules, TopFrames::WhereAndCalled);
    } else {
        folded = foldSharedFrames(frames, stall.lastStack, stall.modules);
        stack = withFramesBelow(frames, stall.lastStack);
    }
    sample.insert(QStringLiteral("frames"), folded);
    stall.lastFrames = std::move(frames);
    stall.lastStack = std::move(stack);
    appendSample(stall.samples, stall.kinds, sample, kind);
}

void StackSampler::appendSample(QJsonArray &samples, QList<SampleKind> &kinds,
                                const QJsonObject &sample, SampleKind kind)
{
    // The same stack as the sample before: that one stands for both (design 0085).
    if (!samples.isEmpty() && kinds.constLast() == kind) {
        QJsonObject last = samples.last().toObject();
        if (last.value(QStringLiteral("frames")) == sample.value(QStringLiteral("frames"))
            && last.value(QStringLiteral("idle")) == sample.value(QStringLiteral("idle"))) {
            last.insert(QStringLiteral("repeats"),
                        last.value(QStringLiteral("repeats")).toInt(1) + 1);
            last.insert(QStringLiteral("lastAtMs"), sample.value(QStringLiteral("atMs")));
            samples.replace(samples.size() - 1, last);
            return;
        }
    }
    samples.append(sample);
    kinds.append(kind);
}

void StackSampler::run()
{
    readApplicationsTables([this] { // while nothing waits for them
        const std::scoped_lock lock(m_mutex);
        return m_stopping;
    });
    std::unique_lock<std::mutex> lock(m_mutex);
    while (!m_stopping) {
        const qint64 now = nowMs();
        const qint64 began = m_lastTickMs.load();
        const Settings settings = settingsAt(now, began);
        const auto it = m_stalls.find(began);
        // Attempts, not samples: a capture that failed is not retried at once.
        const int taken = it == m_stalls.end() ? 0 : it->second.attempts;
        // A stall that lasts is reported while it lasts, once (design 0061).
        const bool reported = it != m_stalls.end() && it->second.reportedAtMs != 0;
        const qint64 ongoingDue = settings.ongoingAfter.count() > 0 && m_onOngoing && !reported
                ? began + kTick.count() + settings.ongoingAfter.count()
                : std::numeric_limits<qint64>::max();
        if (now >= ongoingDue && taken > 0) {
            reportOngoing(lock, began, settings);
            continue;
        }
        qint64 due = 0;
        if (taken == 0) {
            due = began + kTick.count() + settings.threshold.count();
        } else if (taken < settings.maxSamples) {
            // At most a tick: nothing wakes the sampler when this stall ends, and a stall that
            // begins before its next sample was due is sampled at its own threshold (design
            // 0190). Waking early, it finds the same stall and sleeps again.
            due = std::min<qint64>(it->second.lastSampleMs + settings.interval.count(),
                                   now + kTick.count());
        } else {
            due = now + kTick.count(); // the cap is reached: wait for the stall to end
        }
        due = std::min(due, ongoingDue);
        if (now < due) {
            // Woken early by stop() or arm(); a tick only moves "began", checked within a tick
            // while a stall has samples (design 0190).
            m_wake.wait_for(lock, std::chrono::milliseconds(due - now));
            continue;
        }
        if (taken >= settings.maxSamples)
            continue;

        m_inFlight = began;
        lock.unlock();
        ++capturesBegun();
        RawStack raw;
        const QString why = StackCapture::capture(raw, kCaptureTimeout);
        delaySampleNamingForTests();
        FrameNamer namer;
        const QJsonArray frames = why.isEmpty() ? namer.frames(raw) : QJsonArray();
        const qint64 at = nowMs();
        lock.lock();
        m_inFlight = 0;

        Samples &stall = m_stalls[began];
        stall.lastSampleMs = at;
        ++stall.attempts;
        if (frames.isEmpty())
            continue;
        addSample(stall, at - began - kTick.count(), frames, namer.modules());
        // Only the current stall and the one that just ended are kept.
        while (m_stalls.size() > 2)
            m_stalls.erase(m_stalls.begin());
    }
}

} // namespace Sonde::Detail
