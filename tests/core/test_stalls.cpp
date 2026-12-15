// StallEventSource.

#include <sonde/stalleventsource.h>

#include "stalleventsource_p.h"
#include "testsupport.h"

#include <QtCore/QDateTime>
#include <QtCore/QThread>

#include <algorithm>
#include <optional>

#include <gtest/gtest.h>

using namespace Sonde;
using namespace SondeTest;
using namespace std::chrono_literals;

TEST(StallEventSource, ReportsABlockedThreadOnceItIsBack)
{
    StallEventSource source(150ms);
    EXPECT_EQ(source.name(), QStringLiteral("stalls"));
    EXPECT_EQ(source.threshold(), 150ms);
    QList<Event> events;
    QObject::connect(&source, &EventSource::eventOccurred, &source,
                     [&events](const Event &e) { events << e; });

    spin(150);
    // (An idle loop normally reports nothing, but a busy test machine can delay a tick
    // past the threshold too, so only the deliberate block is checked.)
    QThread::msleep(500); // block the thread the source watches
    spin(250);
    const auto blocked = std::find_if(events.cbegin(), events.cend(), [](const Event &e) {
        return e.data.value(QStringLiteral("blockedMs")).toInt() >= 300;
    });
    ASSERT_NE(blocked, events.cend());
    EXPECT_EQ(blocked->level, LogLevel::Warning);
    EXPECT_TRUE(
            blocked->message.startsWith(QStringLiteral("The main thread was blocked for about")));
}

TEST(StallEventSource, SaysWhenAStallBegan)
{
    // It began at the last tick before the block: after the loop started, and before the
    // block itself. (Both times to the millisecond, as the event gives them.)
    StallEventSource source(150ms);
    QList<Event> events;
    QObject::connect(&source, &EventSource::eventOccurred, &source,
                     [&events](const Event &e) { events << e; });
    const QDateTime spinning = QDateTime::currentDateTime();
    spin(150);
    const QDateTime blocking = QDateTime::currentDateTime();
    QThread::msleep(500);
    spin(250);
    const auto blocked = std::find_if(events.cbegin(), events.cend(), [](const Event &e) {
        return e.data.value(QStringLiteral("blockedMs")).toInt() >= 300;
    });
    ASSERT_NE(blocked, events.cend());
    const QDateTime began = QDateTime::fromString(
            blocked->data.value(QStringLiteral("beganAt")).toString(), Qt::ISODateWithMs);
    ASSERT_TRUE(began.isValid())
            << blocked->data.value(QStringLiteral("beganAt")).toString().toStdString();
    EXPECT_GE(began.msecsTo(blocking), -1) << began.toString(Qt::ISODateWithMs).toStdString();
    EXPECT_GE(spinning.msecsTo(began), -1) << began.toString(Qt::ISODateWithMs).toStdString();
}

TEST(StallEventSource, StallsInTheBackgroundAreMarked)
{
    StallEventSource source(150ms);
    source.setBackgroundCheck([] { return true; });
    QList<Event> events;
    QObject::connect(&source, &EventSource::eventOccurred, &source,
                     [&events](const Event &e) { events << e; });
    spin(150);
    QThread::msleep(400);
    spin(250);
    ASSERT_FALSE(events.isEmpty());
    EXPECT_EQ(events.constLast().level, LogLevel::Info);
    EXPECT_TRUE(events.constLast().data.value(QStringLiteral("background")).toBool());
    EXPECT_TRUE(events.constLast().message.contains(QStringLiteral("in the background")));
}

namespace {

/// @brief An ended stall of @p blockedMs, seen in the background or not, with one sample of
///        @p kind at 300 ms (or none), described as the source describes it.
StallEventSourcePrivate::PendingStall described(qint64 blockedMs, bool background,
                                                std::optional<Detail::SampleKind> kind)
{
    StallEventSourcePrivate::PendingStall p;
    p.blockedMs = blockedMs;
    p.background = background;
    Detail::StackSampler::Stall stall;
    if (kind) {
        stall.samples.append(QJsonObject{ { QStringLiteral("atMs"), 300 } });
        stall.kinds.append(*kind);
    }
    StallEventSourcePrivate::describe(p, stall);
    return p;
}

} // namespace

TEST(StallEventSource, ItsSamplesDecideWhatAStallWas)
{
    using Kind = Detail::SampleKind;
    for (const bool background : { false, true }) {
        // A sample in code: a block, at warning, without the background's note.
        const auto block = described(1000, background, Kind::Busy);
        EXPECT_EQ(block.level, LogLevel::Warning);
        EXPECT_EQ(block.message, QStringLiteral("The main thread was blocked for about 1000 ms"));
        EXPECT_FALSE(block.data.contains(QStringLiteral("delayed")));
        // Waiting in its event loop: a delay, at info, in the foreground too.
        const auto delay = described(1000, background, Kind::Waiting);
        EXPECT_EQ(delay.level, LogLevel::Info);
        EXPECT_TRUE(delay.message.startsWith(
                QStringLiteral("The main thread waited about 1000 ms for its timers")))
                << delay.message.toStdString();
        EXPECT_TRUE(delay.data.value(QStringLiteral("delayed")).toBool());
    }
    // No sample to go by: the background decides, as before.
    for (const auto kind : { std::optional<Kind>(), std::optional<Kind>(Kind::Unknown) }) {
        const auto foreground = described(1000, false, kind);
        EXPECT_EQ(foreground.level, LogLevel::Warning);
        EXPECT_EQ(foreground.message,
                  QStringLiteral("The main thread was blocked for about 1000 ms"));
        const auto background = described(1000, true, kind);
        EXPECT_EQ(background.level, LogLevel::Info);
        EXPECT_TRUE(background.message.contains(QStringLiteral("may not be a real block")));
    }
}

TEST(StallEventSource, AFreezeIsABlockWhateverItsSamplesShow)
{
    StallEventSourcePrivate::PendingStall p;
    p.blockedMs = 1000;
    p.background = true;
    p.frozen = true;
    Detail::StackSampler::Stall stall;
    stall.samples.append(QJsonObject{ { QStringLiteral("atMs"), 300 } });
    stall.kinds.append(Detail::SampleKind::Waiting);
    StallEventSourcePrivate::describe(p, stall);
    EXPECT_EQ(p.level, LogLevel::Warning);
    EXPECT_TRUE(p.message.endsWith(QStringLiteral("The main thread was blocked for about 1000 ms")))
            << p.message.toStdString();
}

TEST(MainThreadCalls, AStallNamesTheCallsItWasInOutermostFirst)
{
    using Detail::MainThreadCalls;
    MainThreadCalls calls;
    const std::uint64_t before = calls.begin(QStringLiteral("quick"));
    calls.end(before); // returned at once: no part of the stall below
    const std::uint64_t outer = calls.begin(QStringLiteral("outer"));
    const std::uint64_t inner = calls.begin(QStringLiteral("inner"));
    const qint64 began = MainThreadCalls::nowMs();
    QThread::msleep(150);
    calls.end(inner);
    const qint64 ended = MainThreadCalls::nowMs();

    // A stall that began before both and ended now: outer runs on, inner returned inside it.
    QList<MainThreadCalls::Call> during = calls.during(began - 50, ended, ended - began);
    ASSERT_EQ(during.size(), 2);
    EXPECT_EQ(during.at(0).what, QStringLiteral("outer"));
    EXPECT_EQ(during.at(0).endedMs, -1);
    EXPECT_EQ(during.at(1).what, QStringLiteral("inner"));
    // A call that overlapped a long stall by less than a tick isn't named.
    during = calls.during(began - 50, ended + 5000, 5000);
    EXPECT_FALSE(std::any_of(during.cbegin(), during.cend(), [](const MainThreadCalls::Call &c) {
        return c.what == QStringLiteral("quick");
    }));
    // A stall blocked for less than a tick names a call that covered the block, though its
    // window has a tick before it.
    during = calls.during(began - 100, began + 60, 60);
    EXPECT_TRUE(std::any_of(during.cbegin(), during.cend(), [](const MainThreadCalls::Call &c) {
        return c.what == QStringLiteral("inner");
    }));
    calls.end(outer);
    EXPECT_TRUE(calls.running().isEmpty());

    const QJsonArray json =
            MainThreadCalls::toJson(calls.during(began, ended, ended - began), began);
    ASSERT_EQ(json.size(), 2);
    // The outer call started before the stall: a negative offset.
    EXPECT_LE(json.at(0).toObject().value(QStringLiteral("startedMs")).toInteger(), 0);
    EXPECT_GE(json.at(1).toObject().value(QStringLiteral("ranMs")).toInteger(), 140);
}
