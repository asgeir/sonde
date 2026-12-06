/// @file stalleventsource.cpp
/// @brief Sonde::StallEventSource.

#include <sonde/stalleventsource.h>

#include "freeze_p.h"
#include "stackcapture_p.h"
#include "stalleventsource_p.h"

#include <QtCore/QDateTime>

namespace Sonde {

namespace {

/// @brief Interval of the tick.
constexpr std::chrono::milliseconds kTick = Detail::StackSampler::kTick;

} // namespace

QString StallEventSourcePrivate::startSampling(bool all)
{
    if (sampler && sampler->isRunning()) {
        if (all == allThreads)
            return { };
        stopSampling(); // started with the other setting
    }
    allThreads = all;
    Detail::StackSampler::Settings settings;
    settings.threshold = threshold;
    settings.ongoingAfter = ongoingAfter;
    settings.allThreads = allThreads;
    auto s = std::make_shared<Detail::StackSampler>(settings);
    // On the sampler thread: emitEvent() may be called from any thread, and the server
    // records the event at once, while this source's thread is still blocked.
    s->setOngoingHandler([source = q](const Detail::StackSampler::Ongoing &o) {
        const auto [message, data] = ongoingEvent(o);
        source->emitEvent(LogLevel::Warning, message, QString(), data);
    });
    if (const QString why = s->start(); !why.isEmpty())
        return why;
    sampler = std::move(s);
    return { };
}

std::pair<QString, QJsonObject>
StallEventSourcePrivate::ongoingEvent(const Detail::StackSampler::Ongoing &o)
{
    const Detail::StackSampler::Stall &stall = o.stall;
    QString message = QStringLiteral("The main thread has been blocked for %1 s, and still is")
                              .arg(static_cast<double>(o.blockedMs) / 1000.0, 0, 'f', 1);
    const QDateTime began = QDateTime::currentDateTime().addMSecs(-(o.blockedMs + kTick.count()));
    QJsonObject data{ { QStringLiteral("ongoing"), true },
                      { QStringLiteral("blockedMs"), o.blockedMs },
                      { QStringLiteral("beganAt"), began.toString(Qt::ISODateWithMs) },
                      { QStringLiteral("modules"), stall.modules } };
    if (!stall.isEmpty()) {
        message += QStringLiteral("; %1 stack sample(s) so far:\n").arg(stall.samples.size())
                + Detail::formatSamples(stall.samples, stall.modules);
        data.insert(QStringLiteral("samples"), stall.samples);
    }
    if (Detail::mainThreadFrozen()) {
        // Blocked on purpose (design 0063): Sonde's own frames are on top.
        message = Detail::freezeCause() + QStringLiteral(": ") + message;
        data.insert(QStringLiteral("cause"), Detail::freezeCause());
    }
    if (!stall.threads.isEmpty()) {
        message += QStringLiteral("\nOther threads, at %1 s:\n")
                           .arg(static_cast<double>(o.blockedMs) / 1000.0, 0, 'f', 1)
                + Detail::formatThreads(stall.threads, stall.modules);
        data.insert(QStringLiteral("threads"), stall.threads);
    }
    return { message, data };
}

void StallEventSourcePrivate::stopSampling()
{
    if (sampler) {
        sampler->stop();
        // Nothing is in flight once the sampler thread has ended; the next tick reports them.
        for (PendingStall &p : pending) {
            if (!p.stall)
                p.stall = sampler->takeStall(p.began).value_or(Detail::StackSampler::Stall());
        }
    }
    sampler.reset();
}

StallEventSourcePrivate::PendingStall
StallEventSourcePrivate::stallOf(std::chrono::milliseconds late, bool frozen) const
{
    PendingStall p;
    p.background = inBackground && inBackground();
    p.message = QStringLiteral("The main thread was blocked for about %1 ms").arg(late.count());
    if (p.background) {
        p.message += QStringLiteral(
                " while the application was in the background, where the system may delay "
                "its timers (App Nap, timer coalescing); this may not be a real block");
    }
    // It began at the last tick, when the thread was last seen running: in the events'
    // own clock and format, so a script can tell a block from before its actions (the event
    // itself comes when the block ends, and its stack samples are named).
    const QDateTime began = QDateTime::currentDateTime().addMSecs(-(late + kTick).count());
    p.data = QJsonObject{ { QStringLiteral("blockedMs"), static_cast<qint64>(late.count()) },
                          { QStringLiteral("beganAt"), began.toString(Qt::ISODateWithMs) },
                          { QStringLiteral("background"), p.background } };
    if (frozen) {
        p.message = Detail::freezeCause() + QStringLiteral(": ") + p.message;
        p.data.insert(QStringLiteral("cause"), Detail::freezeCause());
    }
    if (sampler) {
        p.began = sampler->endedStallBegan();
    } else {
        p.stall = Detail::StackSampler::Stall();
    }
    return p;
}

std::optional<StallEventSourcePrivate::PendingStall> StallEventSourcePrivate::takeReady()
{
    if (pending.isEmpty())
        return std::nullopt;
    PendingStall &first = pending.first();
    if (!first.stall) {
        first.stall = sampler ? sampler->takeStall(first.began) : Detail::StackSampler::Stall();
    }
    if (!first.stall)
        return std::nullopt; // its sample is still being named: on a later tick
    PendingStall p = pending.takeFirst();
    const Detail::StackSampler::Stall stall = p.stall.value_or(Detail::StackSampler::Stall());
    if (stall.reportedAtMs > 0) {
        // Reported while it lasted (design 0061): that event has the other threads.
        p.message += QStringLiteral(" (reported while it lasted, at %1 s)")
                             .arg(static_cast<double>(stall.reportedAtMs) / 1000.0, 0, 'f', 1);
        p.data.insert(QStringLiteral("reportedAt"), stall.reportedAtMs);
    }
    if (!stall.isEmpty()) {
        p.message += QStringLiteral("; %1 stack sample(s):\n").arg(stall.samples.size())
                + Detail::formatSamples(stall.samples, stall.modules);
        p.data.insert(QStringLiteral("samples"), stall.samples);
        p.data.insert(QStringLiteral("modules"), stall.modules);
    }
    // Calls a server answered while the thread was blocked, and that finished since.
    QList<Detail::LateCallLog::Entry> late;
    for (const auto &weak : lateCallLogs) {
        if (const auto log = weak.lock())
            late += log->take();
    }
    if (!late.isEmpty()) {
        p.message += QStringLiteral("\nCalls Sonde answered during it, which finished after:")
                + Detail::LateCallLog::describe(late);
        p.data.insert(QStringLiteral("calls"), Detail::LateCallLog::toJson(late));
    }
    return p;
}

StallEventSource::StallEventSource(std::chrono::milliseconds threshold, QObject *parent)
    : EventSource(QStringLiteral("stalls"),
                  QStringLiteral("times the main thread was blocked for more than %1 ms")
                          .arg(qMax(std::chrono::milliseconds(1), threshold).count()),
                  parent),
      d(new StallEventSourcePrivate)
{
    d->q = this;
    d->threshold = qMax(std::chrono::milliseconds(1), threshold);
    d->timer.setTimerType(Qt::PreciseTimer);
    connect(&d->timer, &QTimer::timeout, this, [this] {
        const auto late = std::chrono::milliseconds(d->since.restart()) - kTick;
        const std::shared_ptr<Detail::StackSampler> sampler = d->sampler;
        if (sampler)
            sampler->tick();
        // While armed, shorter stalls than the threshold count too (app_stall_arm).
        const auto reportAbove = sampler ? sampler->effectiveThreshold() : d->threshold;
        // app_freeze blocked the main thread since the previous tick (design 0063).
        const std::uint64_t freezes = Detail::mainThreadFreezes();
        const bool frozen = freezes != d->freezesSeen;
        d->freezesSeen = freezes;
        if (late > reportAbove)
            d->pending.append(d->stallOf(late, frozen));
        // In the order the stalls ended; the application never waits for the sampler.
        while (const auto p = d->takeReady()) {
            emitEvent(p->background ? LogLevel::Info : LogLevel::Warning, p->message, QString(),
                      p->data);
        }
    });
    d->freezesSeen = Detail::mainThreadFreezes();
    d->timer.start(kTick);
    d->since.start();
}

StallEventSource::~StallEventSource()
{
    d->stopSampling();
}

std::chrono::milliseconds StallEventSource::threshold() const
{
    return d->threshold;
}

void StallEventSource::setOngoingAfter(std::chrono::milliseconds after)
{
    d->ongoingAfter = qMax(std::chrono::milliseconds::zero(), after);
    if (d->sampler && d->sampler->isRunning()) {
        // The sampler's defaults are fixed when it starts.
        d->stopSampling();
        d->startSampling(d->allThreads);
    }
}

std::chrono::milliseconds StallEventSource::ongoingAfter() const
{
    return d->ongoingAfter;
}

void StallEventSource::setBackgroundCheck(std::function<bool()> inBackground)
{
    d->inBackground = std::move(inBackground);
}

} // namespace Sonde
