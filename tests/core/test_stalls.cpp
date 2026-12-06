// StallEventSource.

#include <sonde/stalleventsource.h>

#include "testsupport.h"

#include <QtCore/QDateTime>
#include <QtCore/QThread>

#include <algorithm>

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
