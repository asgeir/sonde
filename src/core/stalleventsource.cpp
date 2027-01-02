/// @file stalleventsource.cpp
/// @brief Sonde::StallEventSource.

#include <sonde/stalleventsource.h>

#include "eventsource_p.h"
#include "freeze_p.h"
#include "stackcapture_p.h"
#include "stalleventsource_p.h"

#include <QtCore/QDateTime>

namespace Sonde {

namespace {

/// @brief Interval of the tick.
constexpr std::chrono::milliseconds kTick = Detail::StackSampler::kTick;

/// @brief The schema of a stack's frames: FrameNamer::frames(), after foldLibraryFrames().
QJsonObject framesSchema()
{
    using Schema::property;
    const QJsonObject frame = Detail::closedObject(
            {
                    { QStringLiteral("module"),
                      property(JsonType::Integer, QStringLiteral("Index into modules.")) },
                    { QStringLiteral("offset"),
                      property(JsonType::Integer, QStringLiteral("Offset into the module.")) },
                    { QStringLiteral("name"),
                      property(JsonType::String, QStringLiteral("Function, when known.")) },
                    { QStringLiteral("file"),
                      property(JsonType::String, QStringLiteral("Source file, when known.")) },
                    { QStringLiteral("line"),
                      property(JsonType::Integer, QStringLiteral("Line in file.")) },
                    { QStringLiteral("address"),
                      property(JsonType::String,
                               QStringLiteral("Address in hex, for a frame in no known module.")) },
                    { QStringLiteral("folded"),
                      property(JsonType::Integer,
                               QStringLiteral("A run of this many frames, folded.")) },
                    { QStringLiteral("asBefore"),
                      property(JsonType::Boolean,
                               QStringLiteral("True when the folded frames are the ones the "
                                              "sample before has there; absent when they are "
                                              "library frames.")) },
                    { QStringLiteral("modules"),
                      Schema::arrayProperty(property(JsonType::String, { }),
                                            QStringLiteral("The folded frames' modules.")) },
            },
            { }, QStringLiteral("A frame: in a module, at an address, or folded frames."));
    return Schema::arrayProperty(frame, QStringLiteral("Frames, innermost first."));
}

/// @brief The schema of the events' data: what stallOf(), takeReady() and ongoingEvent() put
///        in it, for a stall that ended and one that still lasts (design 0061).
QJsonObject dataSchema()
{
    using Schema::property;
    const QJsonObject sample = Detail::closedObject(
            { { QStringLiteral("atMs"),
                property(JsonType::Integer, QStringLiteral("When it was taken, into the stall.")) },
              { QStringLiteral("idle"),
                property(JsonType::String,
                         QStringLiteral("\"event loop\" when the thread was waiting there.")) },
              { QStringLiteral("repeats"),
                property(JsonType::Integer,
                         QStringLiteral("How many samples in a row had these frames; one "
                                        "if absent.")) },
              { QStringLiteral("lastAtMs"),
                property(JsonType::Integer, QStringLiteral("When the last of them was taken.")) },
              { QStringLiteral("frames"), framesSchema() } },
            { QStringLiteral("atMs"), QStringLiteral("frames") });
    const QJsonObject module = Detail::closedObject(
            { { QStringLiteral("name"), property(JsonType::String, QStringLiteral("File name.")) },
              { QStringLiteral("path"), property(JsonType::String, QStringLiteral("Full path.")) },
              { QStringLiteral("base"),
                property(JsonType::String, QStringLiteral("Load address, in hex.")) },
              { QStringLiteral("buildId"),
                property(JsonType::String,
                         QStringLiteral("Build ID, Mach-O UUID or PDB signature; may be empty.")) },
              { QStringLiteral("own"),
                property(JsonType::Boolean,
                         QStringLiteral("In a system folder but not stripped, so built here: its "
                                        "frames are kept like the application's.")) } },
            { QStringLiteral("name"), QStringLiteral("path"), QStringLiteral("base"),
              QStringLiteral("buildId") });
    const QJsonObject thread = Detail::closedObject(
            { { QStringLiteral("id"),
                property(JsonType::Integer, QStringLiteral("The system's thread id.")) },
              { QStringLiteral("name"), property(JsonType::String, QStringLiteral("Its name.")) },
              { QStringLiteral("idle"),
                Schema::enumProperty({ QStringLiteral("event loop"), QStringLiteral("thread pool"),
                                       QStringLiteral("system"), QStringLiteral("waiting") },
                                     QStringLiteral("Waiting for work, and where; its frames "
                                                    "only with stacks: \"full\"")) },
              { QStringLiteral("notSampled"),
                property(JsonType::String, QStringLiteral("Why there are no frames.")) },
              { QStringLiteral("frames"), framesSchema() } },
            { QStringLiteral("id"), QStringLiteral("name") });
    const QJsonObject call = Detail::closedObject(
            { { QStringLiteral("call"),
                property(JsonType::String, QStringLiteral("Tool name, or \"reading <uri>\".")) },
              { QStringLiteral("answeredAfterMs"),
                property(JsonType::Integer, QStringLiteral("From its start to Sonde's answer.")) },
              { QStringLiteral("tookMs"),
                property(JsonType::Integer, QStringLiteral("From its start to its end.")) },
              { QStringLiteral("outcome"),
                property(JsonType::String,
                         QStringLiteral("First line of its result, or \"error: \" and why.")) } },
            { QStringLiteral("call"), QStringLiteral("answeredAfterMs"), QStringLiteral("tookMs"),
              QStringLiteral("outcome") });
    const QJsonObject inside = Detail::closedObject(
            { { QStringLiteral("call"),
                property(JsonType::String, QStringLiteral("Tool name, or \"reading <uri>\".")) },
              { QStringLiteral("startedMs"),
                property(JsonType::Integer,
                         QStringLiteral("From the stall's start to the call's; negative if "
                                        "before.")) },
              { QStringLiteral("ranMs"),
                property(JsonType::Integer,
                         QStringLiteral("How long its handler ran; absent while it runs.")) } },
            { QStringLiteral("call"), QStringLiteral("startedMs") });
    return Detail::closedObject(
            {
                    { QStringLiteral("ongoing"),
                      property(JsonType::Boolean,
                               QStringLiteral("True on the event sent while the stall still "
                                              "lasts; absent on the one sent when it ends.")) },
                    { QStringLiteral("blockedMs"),
                      property(JsonType::Integer,
                               QStringLiteral("How late its timer tick came: how long it "
                                              "was blocked, or delayed (so far, if ongoing).")) },
                    { QStringLiteral("beganAt"),
                      property(JsonType::String,
                               QStringLiteral("When it began: local ISO 8601 time, to the ms.")) },
                    { QStringLiteral("background"),
                      property(JsonType::Boolean,
                               QStringLiteral("Ended stalls: the application was in the "
                                              "background, where timers may be delayed.")) },
                    { QStringLiteral("delayed"),
                      property(JsonType::Boolean,
                               QStringLiteral("True when every sample showed the thread idle "
                                              "in its event loop: its timers were held back, "
                                              "nothing blocked it.")) },
                    { QStringLiteral("cause"),
                      property(JsonType::String,
                               QStringLiteral("What blocked it on purpose, e.g. app_freeze.")) },
                    { QStringLiteral("reportedAt"),
                      property(JsonType::Integer,
                               QStringLiteral("Ms into the stall when the ongoing event was "
                                              "sent; that event has the other threads.")) },
                    { QStringLiteral("samples"),
                      Schema::arrayProperty(sample,
                                            QStringLiteral("Stack samples of the main thread.")) },
                    { QStringLiteral("modules"),
                      Schema::arrayProperty(module, QStringLiteral("The modules frames index.")) },
                    { QStringLiteral("threads"),
                      Schema::arrayProperty(
                              thread,
                              QStringLiteral("Ongoing: every other thread, sampled once.")) },
                    { QStringLiteral("insideCalls"),
                      Schema::arrayProperty(inside,
                                            QStringLiteral("Sonde's calls whose handlers ran on "
                                                           "the thread during it, outermost "
                                                           "first.")) },
                    { QStringLiteral("calls"),
                      Schema::arrayProperty(call,
                                            QStringLiteral("Calls Sonde answered during the "
                                                           "stall that finished after it.")) },
            },
            { QStringLiteral("blockedMs"), QStringLiteral("beganAt") });
}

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
    s->setOngoingHandler(
            [source = q, records = callRecords](const Detail::StackSampler::Ongoing &o) {
                const EventText e = ongoingEvent(o, *records);
                source->emitEvent(e.level, e.message, QString(), e.data);
            });
    if (const QString why = s->start(); !why.isEmpty())
        return why;
    sampler = std::move(s);
    return { };
}

StallEventSourcePrivate::EventText
StallEventSourcePrivate::ongoingEvent(const Detail::StackSampler::Ongoing &o,
                                      const Detail::MainThreadCallRecords &records)
{
    const Detail::StackSampler::Stall &stall = o.stall;
    const QString seconds = QString::number(static_cast<double>(o.blockedMs) / 1000.0, 'f', 1);
    const bool delayed = !Detail::mainThreadFrozen()
            && Detail::StackSampler::kindOf(stall, std::nullopt)
                    == Detail::StackSampler::StallKind::Delay;
    QString message = delayed
            ? QStringLiteral("The main thread has waited %1 s for its timers, and still does: it "
                             "is idle in its event loop, so the system is holding them back "
                             "(App Nap, timer coalescing); nothing blocks it")
                      .arg(seconds)
            : QStringLiteral("The main thread has been blocked for %1 s, and still is")
                      .arg(seconds);
    const QDateTime began = QDateTime::currentDateTime().addMSecs(-(o.blockedMs + kTick.count()));
    QJsonObject data{ { QStringLiteral("ongoing"), true },
                      { QStringLiteral("blockedMs"), o.blockedMs },
                      { QStringLiteral("beganAt"), began.toString(Qt::ISODateWithMs) },
                      { QStringLiteral("modules"), stall.modules } };
    if (delayed)
        data.insert(QStringLiteral("delayed"), true);
    if (!stall.isEmpty()) {
        message += QStringLiteral("; %1 stack sample(s) so far:\n").arg(stall.sampleCount())
                + Detail::formatSamples(stall.samples, stall.modules);
        data.insert(QStringLiteral("samples"), stall.samples);
    }
    if (Detail::mainThreadFrozen()) {
        // Blocked on purpose (design 0063): Sonde's own frames are on top.
        message = Detail::freezeCause() + QStringLiteral(": ") + message;
        data.insert(QStringLiteral("cause"), Detail::freezeCause());
    }
    // The calls running now (design 0116).
    const qint64 beganSteadyMs = Detail::MainThreadCalls::nowMs() - o.blockedMs - kTick.count();
    if (const auto calls = records.running(); !calls.isEmpty()) {
        message += Detail::MainThreadCalls::describe(calls, beganSteadyMs);
        data.insert(QStringLiteral("insideCalls"),
                    Detail::MainThreadCalls::toJson(calls, beganSteadyMs));
    }
    if (!stall.threads.isEmpty()) {
        message += QStringLiteral("\nOther threads, at %1 s:\n")
                           .arg(static_cast<double>(o.blockedMs) / 1000.0, 0, 'f', 1)
                + Detail::formatThreads(stall.threads, stall.modules);
        data.insert(QStringLiteral("threads"), stall.threads);
    }
    return { delayed ? LogLevel::Info : LogLevel::Warning, message, data };
}

QString StallEventSourcePrivate::withoutStacks(const Event &event, const QString &instead)
{
    // The message's own words around the stacks stay; the stacks are made from the data again
    // to find them, so a message that isn't as this source writes it is left whole.
    QString message = event.message;
    const QJsonArray modules = event.data.value(QStringLiteral("modules")).toArray();
    const QJsonArray samples = event.data.value(QStringLiteral("samples")).toArray();
    if (!samples.isEmpty()) {
        const QString stacks = QStringLiteral(":\n") + Detail::formatSamples(samples, modules);
        if (const qsizetype at = message.indexOf(stacks); at >= 0)
            message.replace(at, stacks.size(), instead);
    }
    const QJsonArray threads = event.data.value(QStringLiteral("threads")).toArray();
    if (!threads.isEmpty()) {
        const QString stacks = QStringLiteral(":\n") + Detail::formatThreads(threads, modules);
        if (const qsizetype at = message.indexOf(stacks); at >= 0)
            message.replace(at, stacks.size(), QStringLiteral(": %1").arg(threads.size()));
    }
    return message;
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
    p.blockedMs = late.count();
    p.endedSteadyMs = Detail::MainThreadCalls::nowMs();
    p.beganSteadyMs = p.endedSteadyMs - (late + kTick).count();
    p.background = inBackground && inBackground();
    p.frozen = frozen;
    // It began at the last tick, when the thread was last seen running: in the events'
    // own clock and format, so a script can tell a block from before its actions (the event
    // itself comes when the block ends, and its stack samples are named).
    const QDateTime began = QDateTime::currentDateTime().addMSecs(-(late + kTick).count());
    p.data = QJsonObject{ { QStringLiteral("blockedMs"), p.blockedMs },
                          { QStringLiteral("beganAt"), began.toString(Qt::ISODateWithMs) },
                          { QStringLiteral("background"), p.background } };
    if (frozen)
        p.data.insert(QStringLiteral("cause"), Detail::freezeCause());
    if (sampler) {
        p.began = sampler->endedStallBegan();
    } else {
        p.stall = Detail::StackSampler::Stall();
    }
    return p;
}

void StallEventSourcePrivate::describe(PendingStall &p, const Detail::StackSampler::Stall &stall)
{
    using Kind = Detail::StackSampler::StallKind;
    // app_freeze blocks the thread itself, whatever its samples show.
    const Kind kind = p.frozen ? Kind::Block : Detail::StackSampler::kindOf(stall, p.blockedMs);
    if (kind == Kind::Delay) {
        // Waiting in its event loop all along: nothing blocked it (design 0080).
        p.level = LogLevel::Info;
        p.message =
                QStringLiteral("The main thread waited about %1 ms for its timers: it was idle in "
                               "its event loop, so the system held them back (App Nap, timer "
                               "coalescing, or a paused process); nothing blocked it")
                        .arg(p.blockedMs);
        p.data.insert(QStringLiteral("delayed"), true);
        return;
    }
    p.message = QStringLiteral("The main thread was blocked for about %1 ms").arg(p.blockedMs);
    if (kind == Kind::Unknown && p.background) {
        // No sample tells, so the background is the best guess (design 0013).
        p.level = LogLevel::Info;
        p.message += QStringLiteral(
                " while the application was in the background, where the system may delay "
                "its timers (App Nap, timer coalescing); this may not be a real block");
    }
    if (p.frozen)
        p.message = Detail::freezeCause() + QStringLiteral(": ") + p.message;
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
    describe(p, stall);
    if (stall.reportedAtMs > 0) {
        // Reported while it lasted (design 0061): that event has the other threads.
        p.message += QStringLiteral(" (reported while it lasted, at %1 s)")
                             .arg(static_cast<double>(stall.reportedAtMs) / 1000.0, 0, 'f', 1);
        p.data.insert(QStringLiteral("reportedAt"), stall.reportedAtMs);
    }
    if (!stall.isEmpty()) {
        p.message += QStringLiteral("; %1 stack sample(s):\n").arg(stall.sampleCount())
                + Detail::formatSamples(stall.samples, stall.modules);
        p.data.insert(QStringLiteral("samples"), stall.samples);
        p.data.insert(QStringLiteral("modules"), stall.modules);
    }
    // Sonde's calls that the thread was in (design 0116).
    if (const auto inside = callRecords->during(p.beganSteadyMs, p.endedSteadyMs, p.blockedMs);
        !inside.isEmpty()) {
        p.message += Detail::MainThreadCalls::describe(inside, p.beganSteadyMs);
        p.data.insert(QStringLiteral("insideCalls"),
                      Detail::MainThreadCalls::toJson(inside, p.beganSteadyMs));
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

QList<StallEventSourcePrivate::OwedStall> StallEventSourcePrivate::owed() const
{
    QList<OwedStall> out;
    const auto add = [&out, this](qint64 blockedMs, qint64 beganMs, qint64 endedMs) {
        OwedStall o{ blockedMs, beganMs, endedMs, { } };
        if (const auto inside = callRecords->during(beganMs, endedMs, blockedMs); !inside.isEmpty())
            o.inside = Detail::MainThreadCalls::describe(inside, beganMs);
        out << o;
    };
    for (const PendingStall &p : pending)
        add(p.blockedMs, p.beganSteadyMs, p.endedSteadyMs);
    // A block that ended while another timer was due first: the tick that sees it hasn't
    // come yet (design 0189, D2).
    const auto late = std::chrono::milliseconds(since.elapsed()) - kTick;
    const auto reportAbove = sampler ? sampler->effectiveThreshold() : threshold;
    if (timer.isActive() && late > reportAbove) {
        const qint64 now = Detail::MainThreadCalls::nowMs();
        add(late.count(), now - (late + kTick).count(), now);
    }
    return out;
}

StallEventSource::StallEventSource(std::chrono::milliseconds threshold, QObject *parent)
    : EventSource(QStringLiteral("stalls"),
                  QStringLiteral("times the main thread was blocked for more than %1 ms")
                          .arg(qMax(std::chrono::milliseconds(1), threshold).count()),
                  parent),
      d(new StallEventSourcePrivate)
{
    Detail::setEventDataSchema(this, dataSchema());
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
            emitEvent(p->level, p->message, QString(), p->data);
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
