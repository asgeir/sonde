// Stack samples during stalls (design 0016).

#include <sonde/introspectiontools.h>
#include <sonde/server.h>
#include <sonde/stalleventsource.h>

#include "ehunwind_p.h"
#include "freeze_p.h"
#include "server_p.h"
#include "stackcapture_p.h"
#include "stacksampler_p.h"
#include "stalleventsource_p.h"
#include "testsupport.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QElapsedTimer>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonDocument>
#include <QtCore/QList>
#include <QtCore/QScopeGuard>
#include <QtCore/QMutex>
#include <QtCore/QThread>

#include <algorithm>
#include <atomic>
#include <csignal>
#include <functional>
#include <memory>
#include <thread>

#include <gtest/gtest.h>

#if defined(Q_OS_LINUX)
#  include <execinfo.h>
#  include <link.h>
#  include <pthread.h>
#  include <sys/syscall.h>
#  include <unistd.h>

#  include <cstring>
#  include <random>
#  include <vector>
#elif defined(Q_OS_MACOS)
#  include <pthread.h>
#elif defined(Q_OS_WIN)
#  include <qt_windows.h>
#endif

using namespace Sonde;
using namespace SondeTest;
using namespace std::chrono_literals;

// Not static, and never inlined, so it has a name of its own in every sample (on Linux
// only in the module and offset: dladdr() names exported functions only).
Q_NEVER_INLINE void sondeTestBlockTheMainThread(int ms, const std::function<bool()> &until);

/// Blocks for @p ms; then, if @p until is given, until it holds (for at most 10 s more).
void sondeTestBlockTheMainThread(int ms, const std::function<bool()> &until)
{
    // Busy, with calls into the C library, so a signal under TSan is taken soon.
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < ms || (until && timer.elapsed() < ms + 10000 && !until())) {
        QList<QString> list;
        for (int i = 0; i < 50; ++i)
            list.append(QString::number(i));
        QThread::usleep(200);
    }
}

namespace {

/// @brief A server with the state tools and a stalls source, and the stall events it reports.
///
/// A block of B ms shows as a stall of B - 100 to B ms: the source measures how late its
/// 100 ms tick is, and the block may begin anywhere between two ticks. The threshold leaves
/// room for that on both sides.
class StackSamplesTest : public ::testing::Test
{
protected:
    /// @brief Installs the tools and the stalls source.
    void SetUp() override
    {
        installStateTools(server);
        stalls = new StallEventSource(300ms);
        // Kept in the order they were emitted, as the server records them: one from the
        // sampler thread reaches this thread queued, and one emitted here after it, such as
        // the end of the stall it was reported in, could pass it. Each is numbered on the
        // thread that emits it.
        QObject::connect(
                stalls, &EventSource::eventOccurred, stalls,
                [this](const Event &e) {
                    const std::uint64_t n = emitted++;
                    QMetaObject::invokeMethod(stalls, [this, e, n] {
                        const auto at =
                                std::upper_bound(order.cbegin(), order.cend(), n) - order.cbegin();
                        order.insert(at, n);
                        events.insert(at, e);
                    });
                },
                Qt::DirectConnection);
        server.addEventSource(stalls);
        name = uniqueName(QStringLiteral("samples"));
    }

    /// @brief Arms the samplers directly, as app_stall_arm does, for 10 s.
    ///
    /// For tests of the sampler's pace rather than of the tool: called from
    /// blockAndReport()'s beforeBlock, the arming is in place when the block begins.
    void armNow(std::chrono::milliseconds threshold, std::chrono::milliseconds interval,
                int maxSamples)
    {
        Detail::StackSampler::Settings settings;
        settings.threshold = threshold;
        settings.interval = interval;
        settings.maxSamples = maxSamples;
        const auto samplers = ServerPrivate::get(&server)->stackSamplers().first;
        ASSERT_FALSE(samplers.empty());
        for (const auto &sampler : samplers)
            sampler->arm(settings, 10s);
    }

    /// @brief Blocks the main thread for @p ms, then waits up to @p waitMs for the stall to
    ///        be reported; returns the stall event, or an empty one.
    ///
    /// The event may come a tick or more after the block: it waits for a sample still being
    /// named (the first names on Windows load the PDBs).
    /// @p beforeBlock, if given, runs right before the block, with no event-loop turn
    /// between them.
    Event blockAndReport(int ms, int waitMs = 5000, const std::function<void()> &beforeBlock = { })
    {
        return block(ms, waitMs, beforeBlock, { });
    }

    /// @brief As blockAndReport(), but the block lasts until a sample of it is stored.
    ///
    /// For tests that a stall is sampled, not how soon: how soon a busy machine runs the
    /// sampler thread is not the test's to decide. A block of @p ms alone leaves the thread
    /// as little as 100 ms after its first sample is due.
    Event blockUntilSampled(int ms)
    {
        const auto samplers = ServerPrivate::get(&server)->stackSamplers().first;
        return block(ms, 5000, { }, [samplers] {
            return std::any_of(samplers.cbegin(), samplers.cend(), [](const auto &sampler) {
                return !sampler->currentStall().samples.isEmpty();
            });
        });
    }

    /// @brief Blocks for @p ms, then while @p until doesn't hold; see blockAndReport().
    Event block(int ms, int waitMs, const std::function<void()> &beforeBlock,
                const std::function<bool()> &until)
    {
        clearEvents();
        spin(250);
        clearEvents();
        if (beforeBlock)
            beforeBlock();
        sondeTestBlockTheMainThread(ms, until);
        // The stall once it ended: a block @p until keeps going past the source's
        // ongoingAfter (2 s, as under TSan) also brings a "still is" event first.
        const auto isTheStall = [ms](const Event &e) {
            return !e.data.value(QStringLiteral("ongoing")).toBool()
                    && e.data.value(QStringLiteral("blockedMs")).toInt() >= ms / 2;
        };
        waitUntil([&] { return std::any_of(events.cbegin(), events.cend(), isTheStall); }, waitMs);
        const auto it = std::find_if(events.cbegin(), events.cend(), isTheStall);
        return it == events.cend() ? Event() : *it;
    }

    /// @brief Blocks the main thread for @p ms, then waits up to 5 s for the event that ends
    ///        the stall; whether it came. Every event emitted before it is then in events,
    ///        the one reported while the stall lasted included.
    bool blockAndCollect(int ms)
    {
        spin(250);
        clearEvents();
        sondeTestBlockTheMainThread(ms, { });
        const bool ended = waitUntil(
                [&] {
                    return std::any_of(events.cbegin(), events.cend(), [ms](const Event &e) {
                        return !e.data.value(QStringLiteral("ongoing")).toBool()
                                && e.data.value(QStringLiteral("blockedMs")).toInt() >= ms / 2;
                    });
                },
                5000);
        // An event from the sampler thread emitted before the end was posted before it.
        QCoreApplication::sendPostedEvents(stalls);
        return ended;
    }

    /// @brief Forgets the events reported so far.
    void clearEvents()
    {
        events.clear();
        order.clear();
    }

    Server server; ///< The server under test.
    StallEventSource *stalls = nullptr; ///< Its stalls source (the server owns it).
    QList<Event> events; ///< The stall events reported, in the order they were emitted.
    QList<std::uint64_t> order; ///< Each event's number, as emitted.
    std::atomic<std::uint64_t> emitted{ 0 }; ///< Events emitted so far, on any thread.
    QString name; ///< The local socket's name.
};

#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
/// @brief The names of @p event's frames (only macOS and Windows name this program's).
QStringList frameNames(const Event &event)
{
    QStringList names;
    for (const auto &sample : event.data.value(QStringLiteral("samples")).toArray()) {
        for (const auto &f : sample.toObject().value(QStringLiteral("frames")).toArray())
            names << f.toObject().value(QStringLiteral("name")).toString();
    }
    return names;
}
#endif

} // namespace

TEST_F(StackSamplesTest, AStallCarriesSamplesWhileTheServerListens)
{
    ASSERT_TRUE(server.listenLocal(name));
    const Event e = blockUntilSampled(700);
    ASSERT_FALSE(e.message.isEmpty()) << "no stall reported";
    const QJsonArray samples = e.data.value(QStringLiteral("samples")).toArray();
    ASSERT_FALSE(samples.isEmpty()) << e.message.toStdString();
    EXPECT_TRUE(e.message.contains(QStringLiteral("stack sample(s):")));
    const QJsonArray modules = e.data.value(QStringLiteral("modules")).toArray();
    ASSERT_FALSE(modules.isEmpty());

    // Some frame is in this test program, and every module says where it is loaded.
    const QString self = QFileInfo(QCoreApplication::applicationFilePath()).fileName();
    bool inSelf = false;
    for (const auto &m : modules) {
        EXPECT_TRUE(m.toObject()
                            .value(QStringLiteral("base"))
                            .toString()
                            .startsWith(QStringLiteral("0x")));
        if (m.toObject().value(QStringLiteral("name")).toString() == self) {
            inSelf = true;
            EXPECT_FALSE(m.toObject().value(QStringLiteral("buildId")).toString().isEmpty())
                    << "no build ID for " << self.toStdString();
        }
    }
    EXPECT_TRUE(inSelf) << e.message.toStdString();
    // The first sample comes once the threshold has passed, not before.
    EXPECT_GE(samples.first().toObject().value(QStringLiteral("atMs")).toInt(), 290);
#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
    const QStringList names = frameNames(e);
    EXPECT_TRUE(std::any_of(names.cbegin(), names.cend(), [](const QString &n) {
        return n.contains(QStringLiteral("sondeTestBlockTheMainThread"));
    })) << e.message.toStdString();
#endif
    // The event's line summarises the samples; its JSON has them in full.
    EXPECT_TRUE(e.toLine().contains(QStringLiteral("\"samples\":\"("))) << e.toLine().toStdString();
    EXPECT_EQ(e.toJson().value(QStringLiteral("data")).toObject().value(QStringLiteral("samples")),
              QJsonValue(samples));
}

TEST_F(StackSamplesTest, AStallSoonAfterAnotherIsSampled)
{
    // Design 0190: once it had sampled a stall, the sampler slept until its next sample was
    // due, a second later, and a stall that began and ended meanwhile had no samples. The
    // first stall lasts until its sample is stored, so the second begins well inside that
    // second; it lasts 700 ms, and its first sample is due 400 ms in.
    ASSERT_TRUE(server.listenLocal(name));
    const Event first = blockUntilSampled(400);
    ASSERT_FALSE(first.data.value(QStringLiteral("samples")).toArray().isEmpty())
            << first.message.toStdString();
    clearEvents();
    sondeTestBlockTheMainThread(700, { });
    const auto isTheStall = [](const Event &e) {
        return !e.data.value(QStringLiteral("ongoing")).toBool()
                && e.data.value(QStringLiteral("blockedMs")).toInt() >= 350;
    };
    waitUntil([&] { return std::any_of(events.cbegin(), events.cend(), isTheStall); }, 5000);
    const auto second = std::find_if(events.cbegin(), events.cend(), isTheStall);
    ASSERT_NE(second, events.cend()) << "the second stall wasn't reported";
    EXPECT_FALSE(second->data.value(QStringLiteral("samples")).toArray().isEmpty())
            << second->message.toStdString();
}

TEST_F(StackSamplesTest, AStallsMessageWithoutItsStacks)
{
    // Design 0149: app_status's recent stalls, and an input's reply, leave the stacks out,
    // and only them.
    ASSERT_TRUE(server.listenLocal(name));
    Event e = blockUntilSampled(700);
    ASSERT_FALSE(e.data.value(QStringLiteral("samples")).toArray().isEmpty())
            << e.message.toStdString();
    e.message += QStringLiteral("\nInside Sonde's `x` call.");
    const QString brief = StallEventSourcePrivate::withoutStacks(e, QStringLiteral(", in data"));
    EXPECT_TRUE(brief.startsWith(QStringLiteral("The main thread was blocked for about")))
            << brief.toStdString();
    EXPECT_TRUE(
            brief.endsWith(QStringLiteral("stack sample(s), in data\nInside Sonde's `x` call.")))
            << brief.toStdString();
    EXPECT_EQ(brief.count(u'\n'), 1) << brief.toStdString();
}

TEST_F(StackSamplesTest, AppStatusHasTheStacksOfOneStall)
{
    // Design 0152, D1: the newest stall's; of the others, how to get them.
    ASSERT_TRUE(server.listenLocal(name));
    const Event first = blockUntilSampled(700);
    const Event second = blockUntilSampled(700);
    ASSERT_TRUE(first.data.contains(QStringLiteral("samples"))) << first.message.toStdString();
    ASSERT_TRUE(second.data.contains(QStringLiteral("samples"))) << second.message.toStdString();
    const QJsonArray recent = ServerPrivate::get(&server)
                                      ->appStatus()
                                      .structuredContent()
                                      .value(QStringLiteral("recentStalls"))
                                      .toArray();
    ASSERT_GE(recent.size(), 2);
    // The two with samples, as the server has them: what the source emits has no number yet.
    EventFilter filter;
    filter.sources << QStringLiteral("stalls");
    const QList<Event> reported =
            ServerPrivate::get(&server)->queryEvents(filter, static_cast<int>(recent.size()), true);
    ASSERT_EQ(reported.size(), recent.size());
    qsizetype withStacks = 0;
    for (qsizetype i = 0; i < recent.size(); ++i) {
        const Event &event = reported.at(i);
        const QJsonObject entry = recent.at(i).toObject();
        const QJsonObject data = entry.value(QStringLiteral("data")).toObject();
        const QString message = entry.value(QStringLiteral("message")).toString();
        EXPECT_EQ(data.value(QStringLiteral("blockedMs")),
                  event.data.value(QStringLiteral("blockedMs")));
        if (i == recent.size() - 1) {
            EXPECT_EQ(data.value(QStringLiteral("samples")),
                      event.data.value(QStringLiteral("samples")));
            EXPECT_EQ(data.value(QStringLiteral("modules")),
                      event.data.value(QStringLiteral("modules")));
            continue;
        }
        EXPECT_FALSE(data.contains(QStringLiteral("samples")));
        EXPECT_FALSE(data.contains(QStringLiteral("modules")));
        if (!event.data.contains(QStringLiteral("samples")))
            continue;
        ++withStacks;
        EXPECT_TRUE(message.contains(QStringLiteral("event_read {\"sources\": [\"stalls\"], "
                                                    "\"sinceSequence\": %1, \"limit\": 1}")
                                             .arg(event.sequence - 1)))
                << message.toStdString();
    }
    EXPECT_GE(withStacks, 1);
}

TEST_F(StackSamplesTest, ABlockInTheBackgroundIsAWarning)
{
    // The tour's trial run (design 0080): a real block, seen while the application was in
    // the background, came at info with "may not be a real block".
    stalls->setBackgroundCheck([] { return true; });
    ASSERT_TRUE(server.listenLocal(name));
    const auto samplers = ServerPrivate::get(&server)->stackSamplers().first;
    // Until a sample shows the thread in code: one landing in this program's own frames
    // tells nothing on Linux, where they have no names.
    const Event e = block(700, 5000, { }, [samplers] {
        return std::any_of(samplers.cbegin(), samplers.cend(), [](const auto &sampler) {
            return sampler->currentStall().kinds.contains(Detail::SampleKind::Busy);
        });
    });
    ASSERT_FALSE(e.message.isEmpty()) << "no stall reported";
    EXPECT_EQ(e.level, LogLevel::Warning) << e.message.toStdString();
    EXPECT_TRUE(e.message.startsWith(QStringLiteral("The main thread was blocked for about")))
            << e.message.toStdString();
    EXPECT_FALSE(e.message.contains(QStringLiteral("may not be a real block")))
            << e.message.toStdString();
    EXPECT_TRUE(e.data.value(QStringLiteral("background")).toBool());
    EXPECT_FALSE(e.data.contains(QStringLiteral("delayed")));
}

TEST_F(StackSamplesTest, NothingIsSampledWhileTheServerDoesNotListen)
{
    const Event e = blockAndReport(500);
    ASSERT_FALSE(e.message.isEmpty());
    EXPECT_FALSE(e.data.contains(QStringLiteral("samples")));
}

TEST_F(StackSamplesTest, TheApplicationTurnsSamplesOff)
{
    server.setStackSampling(StackSampling::Off);
    EXPECT_EQ(server.stackSampling(), StackSampling::Off);
    ASSERT_TRUE(server.listenLocal(name));
    const Event e = blockAndReport(500);
    ASSERT_FALSE(e.message.isEmpty());
    EXPECT_FALSE(e.data.contains(QStringLiteral("samples")));

    LocalClient c(name);
    c.initialize();
    const QJsonObject status = c.callTool(QStringLiteral("app_status"))
                                       .value(QStringLiteral("structuredContent"))
                                       .toObject()
                                       .value(QStringLiteral("stackSamples"))
                                       .toObject();
    EXPECT_FALSE(status.value(QStringLiteral("on")).toBool());
    EXPECT_TRUE(status.value(QStringLiteral("why"))
                        .toString()
                        .contains(QStringLiteral("setStackSampling")));
    // Off means off: arming is refused, with the reason.
    const QString armed = c.callToolText(QStringLiteral("app_stall_arm"));
    EXPECT_TRUE(armed.contains(QStringLiteral("Stack samples are off"))) << armed.toStdString();

    // On again, it samples.
    server.setStackSampling(StackSampling::DuringStalls);
    EXPECT_FALSE(blockUntilSampled(500).data.value(QStringLiteral("samples")).toArray().isEmpty());
}

TEST_F(StackSamplesTest, TheUserTurnsSamplesOff)
{
    qputenv("SONDE_STACK_SAMPLES", "off");
    ASSERT_TRUE(server.listenLocal(name));
    const Event e = blockAndReport(500);
    qunsetenv("SONDE_STACK_SAMPLES");
    ASSERT_FALSE(e.message.isEmpty());
    EXPECT_FALSE(e.data.contains(QStringLiteral("samples")));
    LocalClient c(name);
    c.initialize();
    EXPECT_TRUE(c.callToolText(QStringLiteral("app_status"))
                        .contains(QStringLiteral("turned off by SONDE_STACK_SAMPLES")));
}

TEST_F(StackSamplesTest, ArmingSamplesAStallBelowTheThreshold)
{
    ASSERT_TRUE(server.listenLocal(name));
    LocalClient c(name);
    c.initialize();
    const QString armed = c.callToolText(
            QStringLiteral("app_stall_arm"),
            { { QStringLiteral("thresholdMs"), 40 }, { QStringLiteral("intervalMs"), 20 } });
    EXPECT_TRUE(armed.startsWith(QStringLiteral("Armed"))) << armed.toStdString();
    // A stall of 150 to 250 ms, below the source's 300 ms threshold: reported, and sampled,
    // only because armed. (How many samples fit depends on how soon a busy machine runs the
    // sampler thread; ManySamplesWhileTheThreadAllocates compares the pace.)
    const Event e = blockUntilSampled(250);
    ASSERT_FALSE(e.message.isEmpty()) << "a stall below the threshold wasn't reported";
    EXPECT_FALSE(e.data.value(QStringLiteral("samples")).toArray().isEmpty())
            << e.message.toStdString();
}

TEST_F(StackSamplesTest, AnArmingCoversEveryStallUntilItRunsOut)
{
    // Design 0044: a stall on the way to the one armed for, such as a late tick or the
    // click's own, doesn't take the arming. Armed for the longest the tool allows, so both
    // stalls are inside it however long a busy machine takes to sample and report each.
    ASSERT_TRUE(server.listenLocal(name));
    LocalClient c(name);
    c.initialize();
    const auto arm = [&c](int forMs) {
        return c.callToolText(QStringLiteral("app_stall_arm"),
                              { { QStringLiteral("thresholdMs"), 40 },
                                { QStringLiteral("intervalMs"), 20 },
                                { QStringLiteral("forMs"), forMs } });
    };
    EXPECT_TRUE(arm(60000).startsWith(QStringLiteral("Armed")));
    for (int i = 0; i < 2; ++i) {
        const Event e = blockUntilSampled(250);
        ASSERT_FALSE(e.message.isEmpty()) << "stall " << i << " wasn't reported";
        EXPECT_FALSE(e.data.value(QStringLiteral("samples")).toArray().isEmpty())
                << "stall " << i << ": " << e.message.toStdString();
    }

    // An arming runs out at its deadline: one of 1 ms, which replaces the first, has run out
    // by the time block() has spun 250 ms, and a stall below the source's threshold isn't
    // reported (in the 250 ms a reported one would take, when no sample is being named).
    EXPECT_TRUE(arm(1).startsWith(QStringLiteral("Armed")));
    const Event after = blockAndReport(200, 250);
    EXPECT_TRUE(after.message.isEmpty()) << after.message.toStdString();
}

TEST_F(StackSamplesTest, ManySamplesWhileTheThreadAllocates)
{
    // Close sampling of a busy, allocating thread: for the sanitizer builds above all, where
    // a sample taken at the wrong moment would deadlock or be reported; and the pace an
    // arming asks for. Each sample is taken an interval after the previous one was captured
    // and named, so how many fit in a stall depends on how long a capture takes on this
    // machine (about 70 ms each on a busy CI runner). So the pace is compared, not counted:
    // in stalls of the same length, sampling every 10 ms gives at least twice as many as
    // every 300 ms, for any capture time up to about 250 ms.
    ASSERT_TRUE(server.listenLocal(name));
    const Event close = blockAndReport(1500, 5000, [this] { armNow(20ms, 10ms, 1000); });
    const Event wide = blockAndReport(1500, 5000, [this] { armNow(20ms, 300ms, 1000); });
    ASSERT_FALSE(close.message.isEmpty());
    ASSERT_FALSE(wide.message.isEmpty());
    // Samples, not entries: identical samples in a row are one entry with "repeats" (0085),
    // and a thread busy in one loop gives many of those when sampled closely.
    const auto samplesIn = [](const Event &e) {
        qsizetype n = 0;
        for (const auto &entry : e.data.value(QStringLiteral("samples")).toArray())
            n += entry.toObject().value(QStringLiteral("repeats")).toInt(1);
        return n;
    };
    const qsizetype closeSamples = samplesIn(close);
    const qsizetype wideSamples = samplesIn(wide);
    EXPECT_GE(wideSamples, 1);
    EXPECT_GE(closeSamples, 2 * wideSamples) << closeSamples << " against " << wideSamples;
}

TEST(StackSamplesFormat, IdenticalSamplesAreFolded)
{
    const QJsonArray modules{ QJsonObject{ { QStringLiteral("name"), QStringLiteral("app") },
                                           { QStringLiteral("base"), QStringLiteral("0x1000") } } };
    const QJsonArray frames{
        QJsonObject{
                { QStringLiteral("module"), 0 },
                { QStringLiteral("offset"), 0x40 },
                { QStringLiteral("name"), QStringLiteral("Export::run(QString const&) const") } },
        QJsonObject{ { QStringLiteral("module"), 0 }, { QStringLiteral("offset"), 0x99 } },
    };
    const QJsonArray samples{
        QJsonObject{ { QStringLiteral("atMs"), 300 }, { QStringLiteral("frames"), frames } },
        QJsonObject{ { QStringLiteral("atMs"), 1300 }, { QStringLiteral("frames"), frames } },
        QJsonObject{ { QStringLiteral("atMs"), 2300 }, { QStringLiteral("frames"), frames } },
    };
    const QString text = Detail::formatSamples(samples, modules);
    EXPECT_TRUE(text.contains(QStringLiteral("at 300 ms:"))) << text.toStdString();
    EXPECT_TRUE(text.contains(QStringLiteral("at 1300 ms, at 2300 ms: the same")))
            << text.toStdString();
    // The parameter list is elided in the text; an unnamed frame is module and offset.
    EXPECT_TRUE(text.contains(QStringLiteral("Export::run(…) const  (app)"))) << text.toStdString();
    EXPECT_TRUE(text.contains(QStringLiteral("app+0x99"))) << text.toStdString();
}

namespace {

/// @brief Frames named @p names, top first, as FrameNamer gives them (an empty name: an
///        unnamed frame, module and offset only).
QJsonArray framesNamed(const QStringList &names)
{
    QJsonArray frames;
    for (const QString &n : names) {
        QJsonObject f{ { QStringLiteral("module"), 0 }, { QStringLiteral("offset"), 0x10 } };
        if (!n.isEmpty())
            f.insert(QStringLiteral("name"), n);
        frames.append(f);
    }
    return frames;
}

} // namespace

TEST(StackSampleThreads, ThoseNotSampledAreFoldedByWhy)
{
    QJsonArray threads;
    const auto add = [&threads](const QString &called, const QString &why) {
        threads.append(QJsonObject{ { QStringLiteral("id"), 100 + threads.size() },
                                    { QStringLiteral("name"), called },
                                    { QStringLiteral("notSampled"), why } });
    };
    const QString blocked = QStringLiteral("the thread didn't take the signal");
    for (int i = 8; i < 12; ++i)
        add(QStringLiteral("llvmpipe-%1").arg(i), blocked);
    for (int i = 0; i < 3; ++i)
        add(QStringLiteral("app"), blocked);
    add(QStringLiteral("disk$0"), blocked);
    add(QStringLiteral("disk$1"), blocked);
    add({ }, blocked);
    add(QStringLiteral("gone"), QStringLiteral("it ended"));
    EXPECT_EQ(Detail::formatThreads(threads, { }).toStdString(),
              "  1 thread(s) not sampled, as it ended: gone\n"
              "  10 thread(s) not sampled, as the thread didn't take the signal: "
              "llvmpipe-8 to llvmpipe-11, app (3 threads), disk$0, disk$1, thread 109");
}

namespace {

/// @brief A C library, Qt Core and the application, as a stall's data lists its modules.
QJsonArray threeModules()
{
    const auto module = [](const char *name, const char *path) {
        return QJsonObject{ { QStringLiteral("name"), QLatin1StringView(name) },
                            { QStringLiteral("path"), QLatin1StringView(path) } };
    };
    return { module("libc.so.6", "/lib/aarch64-linux-gnu/libc.so.6"),
             module("libQt6Core.so.6", "/lib/aarch64-linux-gnu/libQt6Core.so.6"),
             module("player", "/home/user/build/player") };
}

/// @brief A frame in module @p module, named @p name unless it is empty.
QJsonObject frameIn(int module, const QString &name = { })
{
    QJsonObject f{ { QStringLiteral("module"), module }, { QStringLiteral("offset"), 0x10 } };
    if (!name.isEmpty())
        f.insert(QStringLiteral("name"), name);
    return f;
}

/// @brief A thread pool's thread waiting for a task, as Qt's release build gives it, without
///        the name of QThreadPoolThread::run (tour run 19); @p own adds a frame of the
///        application's below the wait.
QJsonArray poolThreadWaiting(bool own = false)
{
    QJsonArray frames{ frameIn(0),
                       frameIn(0),
                       frameIn(0),
                       frameIn(0, QStringLiteral("pthread_cond_timedwait")),
                       frameIn(1, QStringLiteral("QWaitCondition::wait(QMutex*, QDeadlineTimer)")),
                       frameIn(1),
                       frameIn(1) };
    if (own)
        frames.append(frameIn(2, QStringLiteral("Decoder::run()")));
    frames.append(frameIn(0));
    return frames;
}

} // namespace

TEST(StackSampleThreads, QtsThreadWaitingWithoutItsSymbolsIsIdle)
{
    // Design 0200, D1: none of the application's frames, and a wait at the top.
    const QJsonArray modules = threeModules();
    EXPECT_TRUE(Detail::idleIn(poolThreadWaiting()).isEmpty()) << "the case D1 is for";
    EXPECT_TRUE(Detail::waitsInLibraries(poolThreadWaiting(), modules));
    const QJsonArray polling{ frameIn(0), frameIn(0, QStringLiteral("poll")), frameIn(1) };
    EXPECT_TRUE(Detail::waitsInLibraries(polling, modules));
}

TEST(StackSampleThreads, AThreadWithTheApplicationsFrameKeepsThem)
{
    // A task waiting on a lock of its own, as in a deadlock: it may be what the main thread
    // waits for.
    EXPECT_FALSE(Detail::waitsInLibraries(poolThreadWaiting(true), threeModules()));
}

TEST(StackSampleThreads, QtsThreadAtWorkKeepsItsFrames)
{
    const QJsonArray modules = threeModules();
    const QJsonArray working{ frameIn(1, QStringLiteral("QImageReader::read(QImage*)")),
                              frameIn(1, QStringLiteral("QWaitCondition::wait(QMutex*)")),
                              frameIn(0) };
    EXPECT_FALSE(Detail::waitsInLibraries(working, modules));
    const QJsonArray unnamed{ frameIn(0), frameIn(1) };
    EXPECT_FALSE(Detail::waitsInLibraries(unnamed, modules)) << "no telling what it does";
    const QJsonArray unknown{ frameIn(0, QStringLiteral("poll")), frameIn(7) };
    EXPECT_FALSE(Detail::waitsInLibraries(unknown, modules)) << "a module not listed";
}

TEST(StackSampleThreads, ThreadsWaitingInLibrariesAreALine)
{
    QJsonArray threads{ QJsonObject{ { QStringLiteral("id"), 151 },
                                     { QStringLiteral("name"), QStringLiteral("QXcbEventQueue") },
                                     { QStringLiteral("idle"), QStringLiteral("waiting") } } };
    for (int i = 0; i < 6; ++i) {
        threads.append(QJsonObject{ { QStringLiteral("id"), 1739 + i },
                                    { QStringLiteral("name"), QStringLiteral("Thread (pooled)") },
                                    { QStringLiteral("idle"), QStringLiteral("waiting") } });
    }
    EXPECT_EQ(Detail::formatThreads(threads, { }).toStdString(),
              "  7 thread(s) waiting in Qt's or the system's code, none in the application's: "
              "QXcbEventQueue, Thread (pooled) (6 threads)");
}

TEST(StackSampleThreads, AnIdleThreadIsGivenWithoutItsFrames)
{
    // Design 0200, D2.
    const QJsonArray frames = poolThreadWaiting();
    const QJsonArray threads{ QJsonObject{ { QStringLiteral("id"), 1 },
                                           { QStringLiteral("name"), QStringLiteral("a") },
                                           { QStringLiteral("idle"), QStringLiteral("waiting") },
                                           { QStringLiteral("frames"), frames } },
                              QJsonObject{ { QStringLiteral("id"), 2 },
                                           { QStringLiteral("name"), QStringLiteral("b") },
                                           { QStringLiteral("frames"), frames } },
                              QJsonObject{ { QStringLiteral("id"), 3 },
                                           { QStringLiteral("name"), QStringLiteral("c") },
                                           { QStringLiteral("notSampled"),
                                             QStringLiteral("it ended") } } };
    const QJsonArray shown = Detail::withoutIdleFrames(threads);
    ASSERT_EQ(shown.size(), 3);
    EXPECT_EQ(shown.at(0).toObject(),
              (QJsonObject{ { QStringLiteral("id"), 1 },
                            { QStringLiteral("name"), QStringLiteral("a") },
                            { QStringLiteral("idle"), QStringLiteral("waiting") } }));
    EXPECT_EQ(shown.at(1), threads.at(1));
    EXPECT_EQ(shown.at(2), threads.at(2));
    // The text is the same from either: an idle thread is a name in a line.
    EXPECT_EQ(Detail::formatThreads(shown, threeModules()),
              Detail::formatThreads(threads, threeModules()));
}

TEST(StackSampleThreads, WhereIsTheApplicationsTopFrame)
{
    const QJsonArray modules = threeModules();
    EXPECT_EQ(Detail::whereIn(poolThreadWaiting(true), modules).toStdString(),
              "Decoder::run()  (player)");
    EXPECT_EQ(Detail::whereIn(poolThreadWaiting(), modules).toStdString(),
              "pthread_cond_timedwait  (libc.so.6)")
            << "none of the application's: the top named frame";
    EXPECT_TRUE(Detail::whereIn({ frameIn(0) }, modules).isEmpty());
    // Sonde's and the C++ library's code linked into the application isn't its own.
    const QJsonArray frozen{ frameIn(2, QStringLiteral("void std::this_thread::sleep_until<…>(…)")),
                             frameIn(2, QStringLiteral("Sonde::Detail::freezeMainThread(int)")),
                             frameIn(2, QStringLiteral("Player::Supervisor::freeze()")) };
    EXPECT_EQ(Detail::whereIn(frozen, modules).toStdString(),
              "Player::Supervisor::freeze()  (player)");
}

TEST(StackSampleKind, AGuiMainThreadWaitingOnMacOSIsWaiting)
{
    // As sampled from a QGuiApplication's main thread, idle, on macOS 26 with Qt 6.10
    // (2026-12-09): QCocoaEventDispatcher, not QEventDispatcher..., waits at the top.
    const QJsonArray frames = framesNamed({
            QStringLiteral("mach_msg2_trap"),
            QStringLiteral("mach_msg2_internal"),
            QStringLiteral("mach_msg_overwrite"),
            QStringLiteral("mach_msg"),
            QStringLiteral("__CFRunLoopServiceMachPort"),
            QStringLiteral("__CFRunLoopRun"),
            QStringLiteral("_CFRunLoopRunSpecificWithOptions"),
            QStringLiteral("RunCurrentEventLoopInMode"),
            QStringLiteral("ReceiveNextEventCommon"),
            QStringLiteral("_BlockUntilNextEventMatchingListInMode"),
            QStringLiteral("_DPSBlockUntilNextEventMatchingListInMode"),
            QStringLiteral("_DPSNextEvent"),
            QStringLiteral("-[NSApplication(NSEventRouting) "
                           "_nextEventMatchingEventMask:untilDate:inMode:dequeue:]"),
            QStringLiteral("-[NSApplication(NSEventRouting) "
                           "nextEventMatchingMask:untilDate:inMode:dequeue:]"),
            QStringLiteral("-[NSApplication run]"),
            QStringLiteral("QCocoaEventDispatcher::processEvents(QFlags<QEventLoop::"
                           "ProcessEventsFlag>)"),
            QStringLiteral("QEventLoop::exec(QFlags<QEventLoop::ProcessEventsFlag>)"),
            QStringLiteral("QCoreApplication::exec()"),
            QStringLiteral("main"),
            QStringLiteral("start"),
    });
    EXPECT_EQ(Detail::idleIn(frames), QStringLiteral("event loop"));
    EXPECT_EQ(Detail::sampleKind(frames), Detail::SampleKind::Waiting);
}

TEST(StackSampleKind, OtherEventDispatchersWaitingAreWaiting)
{
    // Linux with GLib, and Windows; the application's own main() unnamed on Linux.
    EXPECT_EQ(Detail::sampleKind(framesNamed({
                      QStringLiteral("poll"),
                      QStringLiteral("g_main_context_iteration"),
                      QStringLiteral("QEventDispatcherGlib::processEvents(QFlags<QEventLoop::"
                                     "ProcessEventsFlag>)"),
                      QStringLiteral("QEventLoop::exec(QFlags<QEventLoop::ProcessEventsFlag>)"),
                      QString(),
                      QStringLiteral("__libc_start_main"),
              })),
              Detail::SampleKind::Waiting);
    EXPECT_EQ(Detail::sampleKind(framesNamed({
                      QStringLiteral("NtUserMsgWaitForMultipleObjectsEx"),
                      QStringLiteral("MsgWaitForMultipleObjectsEx"),
                      QStringLiteral("QEventDispatcherWin32::processEvents(QFlags<QEventLoop::"
                                     "ProcessEventsFlag>)"),
                      QStringLiteral("QWindowsGuiEventDispatcher::processEvents(QFlags<"
                                     "QEventLoop::ProcessEventsFlag>)"),
                      QStringLiteral("QEventLoop::exec(QFlags<QEventLoop::ProcessEventsFlag>)"),
              })),
              Detail::SampleKind::Waiting);
}

TEST(StackSampleKind, CodeOrALockIsBusy)
{
    // The application's code, unnamed (Linux), called from Qt's.
    EXPECT_EQ(Detail::sampleKind(framesNamed({
                      QString(),
                      QString(),
                      QStringLiteral("QMetaObject::activate(QObject*, int, void**)"),
                      QStringLiteral("QAbstractButton::clicked(bool)"),
                      QStringLiteral("QEventDispatcherGlib::processEvents(QFlags<QEventLoop::"
                                     "ProcessEventsFlag>)"),
              })),
              Detail::SampleKind::Busy);
    // Waiting on a lock from the event loop's dispatch is a block, not the loop's wait.
    EXPECT_EQ(Detail::sampleKind(framesNamed({
                      QStringLiteral("__psynch_mutexwait"),
                      QStringLiteral("QBasicMutex::lockInternal()"),
                      QStringLiteral("Exporter::waitForLock()"),
                      QStringLiteral("QCocoaEventDispatcher::processEvents(QFlags<QEventLoop::"
                                     "ProcessEventsFlag>)"),
              })),
              Detail::SampleKind::Busy);
}

TEST(StackSampleKind, NoNamedCodeIsUnknown)
{
    // Qt on Windows without its PDBs: the event loop can't be seen, nor any code.
    EXPECT_EQ(Detail::sampleKind(framesNamed({
                      QStringLiteral("NtUserMsgWaitForMultipleObjectsEx"),
                      QStringLiteral("MsgWaitForMultipleObjectsEx"),
                      QString(),
                      QString(),
                      QStringLiteral("main"),
              })),
              Detail::SampleKind::Unknown);
    EXPECT_EQ(Detail::sampleKind({ }), Detail::SampleKind::Unknown);
}

TEST(StackSampleKind, AStallIsABlockADelayOrUnknown)
{
    using Kind = Detail::SampleKind;
    using Stall = Detail::StackSampler::StallKind;
    const auto stall = [](const QList<std::pair<int, Kind>> &samples) {
        Detail::StackSampler::Stall s;
        for (const auto &[at, kind] : samples) {
            s.samples.append(QJsonObject{ { QStringLiteral("atMs"), at } });
            s.kinds.append(kind);
        }
        return s;
    };
    const auto kindOf = &Detail::StackSampler::kindOf;
    EXPECT_EQ(kindOf(stall({ { 300, Kind::Busy } }), 1000), Stall::Block);
    EXPECT_EQ(kindOf(stall({ { 300, Kind::Waiting }, { 1300, Kind::Waiting } }), 2000),
              Stall::Delay);
    // Busy and waiting: something blocked it for part of the stall.
    EXPECT_EQ(kindOf(stall({ { 300, Kind::Waiting }, { 1300, Kind::Busy } }), 2000), Stall::Block);
    // A waiting sample in the last tick may have come after a block ended.
    EXPECT_EQ(kindOf(stall({ { 320, Kind::Waiting } }), 380), Stall::Unknown);
    EXPECT_EQ(kindOf(stall({ { 320, Kind::Waiting } }), 420), Stall::Delay);
    // ... but not while the stall still lasts.
    EXPECT_EQ(kindOf(stall({ { 320, Kind::Waiting } }), std::nullopt), Stall::Delay);
    EXPECT_EQ(kindOf(stall({ { 300, Kind::Unknown }, { 1300, Kind::Waiting } }), 2000),
              Stall::Delay);
    EXPECT_EQ(kindOf(stall({ { 300, Kind::Unknown } }), 1000), Stall::Unknown);
    EXPECT_EQ(kindOf(stall({ }), 1000), Stall::Unknown);
}

TEST(StackSamplesFormat, AWaitingSampleIsOneLine)
{
    const QJsonArray samples{ QJsonObject{
            { QStringLiteral("atMs"), 310 },
            { QStringLiteral("idle"), QStringLiteral("event loop") },
            { QStringLiteral("frames"), framesNamed({ QStringLiteral("mach_msg2_trap") }) } } };
    const QString text = Detail::formatSamples(samples, QJsonArray{ QJsonObject{ } });
    EXPECT_EQ(text, QStringLiteral("  at 310 ms: waiting in the event loop"));
}

TEST(StackSamplesFormat, LibraryFramesAreFolded)
{
    const auto module = [](const char *name, const char *path) {
        return QJsonObject{ { QStringLiteral("name"), QLatin1StringView(name) },
                            { QStringLiteral("path"), QLatin1StringView(path) } };
    };
    const QJsonArray modules{
        module("app", "/home/me/build/app"),
        module("libQt6Core.so.6", "/opt/Qt/6.8.1/lib/libQt6Core.so.6"),
        module("libc.so.6", "/usr/lib/x86_64-linux-gnu/libc.so.6"),
    };
    const auto frame = [](int moduleIndex, const char *name) {
        return QJsonObject{ { QStringLiteral("module"), moduleIndex },
                            { QStringLiteral("offset"), 0x10 },
                            { QStringLiteral("name"), QLatin1StringView(name) } };
    };
    const QJsonArray frames{
        // The top five are kept, whatever they are.
        frame(2, "read"),
        frame(1, "QIODevice::read(char*, long long)"),
        frame(1, "QFile::readData(char*, long long)"),
        frame(0, "Loader::readAll()"),
        frame(1, "QObject::event(QEvent*)"),
        // Two Qt frames: folded.
        frame(1, "QCoreApplication::notify(QObject*, QEvent*)"),
        frame(1, "QCoreApplicationPrivate::sendThroughObjectEventFilters(QObject*, QEvent*)"),
        frame(0, "Loader::load(QString const&)"),
        // One library frame between the application's: kept.
        frame(1, "QMetaObject::activate(QObject*, int, void**)"),
        frame(0, "Window::onOpen()"),
        // Standard library templates in the application's own binary, one with a return
        // type in its demangled name: folded.
        frame(0,
              "std::_Function_handler<void (), std::_Bind<void (Window::*(Window*))()> >::"
              "_M_invoke(std::_Any_data const&)"),
        frame(0,
              "void std::__invoke_impl<void, void (Window::*&)(), Window*&>(std::__invoke_memfun_"
              "deref, void (Window::*&)(), Window*&)"),
        frame(0, "main"),
        frame(1, "QEventLoop::exec(QFlags<QEventLoop::ProcessEventsFlag>)"),
        frame(1, "QCoreApplication::exec()"),
        // The bottom frame is kept.
        frame(2, "__libc_start_main"),
    };
    const QJsonArray folded = Detail::foldLibraryFrames(frames, modules);
    QStringList shape;
    for (const auto &v : folded) {
        const QJsonObject f = v.toObject();
        if (f.contains(QStringLiteral("folded"))) {
            QStringList names;
            for (const auto &m : f.value(QStringLiteral("modules")).toArray())
                names << m.toString();
            shape << QStringLiteral("[%1 in %2]")
                             .arg(f.value(QStringLiteral("folded")).toInt())
                             .arg(names.join(QLatin1Char(',')));
        } else {
            shape << f.value(QStringLiteral("name")).toString().section(QLatin1Char('('), 0, 0);
        }
    }
    EXPECT_EQ(shape.join(QStringLiteral(" | ")),
              QStringLiteral("read | QIODevice::read | QFile::readData | Loader::readAll | "
                             "QObject::event | [2 in libQt6Core.so.6] | Loader::load | "
                             "QMetaObject::activate | Window::onOpen | [2 in app] | main | "
                             "[2 in libQt6Core.so.6] | __libc_start_main"));

    // The text says the same.
    const QString text =
            Detail::formatSamples(QJsonArray{ QJsonObject{ { QStringLiteral("atMs"), 300 },
                                                           { QStringLiteral("frames"), folded } } },
                                  modules);
    EXPECT_TRUE(text.contains(QStringLiteral("... 2 frames in libQt6Core.so.6")))
            << text.toStdString();
    EXPECT_TRUE(text.contains(QStringLiteral("... 2 frames in app"))) << text.toStdString();
}

TEST(StackSamplesFormat, QtTemplatesAndSondeFramesAreFolded)
{
    // Design 0085: Qt's inline code and Sonde's own frames, in the application's module, are
    // library frames too, by name; a Qt class that isn't a template is the application's
    // as far as Sonde can tell.
    const auto module = [](const char *name) {
        return QJsonObject{ { QStringLiteral("name"), QLatin1StringView(name) },
                            { QStringLiteral("path"),
                              QStringLiteral("/home/me/build/") + QLatin1StringView(name) } };
    };
    const QJsonArray modules{ module("app"), module("libSondeCore.so.1") };
    const auto frame = [](int moduleIndex, const char *name) {
        return QJsonObject{ { QStringLiteral("module"), moduleIndex },
                            { QStringLiteral("offset"), 0x10 },
                            { QStringLiteral("name"), QLatin1StringView(name) } };
    };
    const QJsonArray frames{
        frame(0, "QString::~QString()"),
        frame(0, "QArrayDataPointer<char16_t>::~QArrayDataPointer()"),
        frame(0, "top 3"),
        frame(0, "top 4"),
        frame(0, "top 5"),
        frame(0, "QArrayDataPointer<QString>::~QArrayDataPointer()"),
        frame(0, "QList<QString>::~QList()"),
        frame(0, "prepareBatch(QList<QString> const&, int)"),
        frame(0, "QString::toLower() &&"),
        frame(0, "QMyWidget::refresh()"),
        frame(0,
              "void QtPrivate::FunctorCallBase::call_internal<void, QtPrivate::FunctorCall<"
              "std::__1::integer_sequence<unsigned long>, QtPrivate::List<>, void>>(void**)"),
        frame(0, "QtPrivate::QSlotObjectBase::call(QObject*, void**)"),
        frame(0, "Window::onOpen()"),
        frame(0, "Sonde::(anonymous namespace)::objectInvoke(Sonde::ToolCall const&)"),
        frame(1, "Sonde::ServerPrivate::handleToolsCall()"),
        frame(1, "unnamed in Sonde's library"),
        frame(0, "main"),
    };
    QStringList shape;
    for (const auto &v : Detail::foldLibraryFrames(frames, modules)) {
        const QJsonObject f = v.toObject();
        shape << (f.contains(QStringLiteral("folded"))
                          ? QStringLiteral("[%1]").arg(f.value(QStringLiteral("folded")).toInt())
                          : f.value(QStringLiteral("name"))
                                    .toString()
                                    .section(QLatin1Char('('), 0, 0));
    }
    EXPECT_EQ(shape.join(QStringLiteral(" | ")),
              QStringLiteral("QString::~QString | QArrayDataPointer<char16_t>::~QArrayDataPointer"
                             " | top 3 | top 4 | top 5 | [2] | prepareBatch | QString::toLower | "
                             "QMyWidget::refresh | [2] | Window::onOpen | [3] | main"));
}

/// @brief @p frames as text: each name without its parameters, a folded run as "[n]", and one
///        shared with the sample before as "<n>".
QString namesIn(const QJsonArray &frames)
{
    QStringList shape;
    for (const auto &v : frames) {
        const QJsonObject f = v.toObject();
        const QString count = QString::number(f.value(QStringLiteral("folded")).toInt());
        if (f.value(QStringLiteral("asBefore")).toBool()) {
            shape << u'<' + count + u'>';
        } else if (f.contains(QStringLiteral("folded"))) {
            shape << u'[' + count + u']';
        } else {
            shape << f.value(QStringLiteral("name")).toString().section(u'(', 0, 0);
        }
    }
    return shape.join(u' ');
}

/// @brief The names of a stack from "move" down to "work", the application's, by way of
///        @p between more of Qt's functions.
QStringList downToWork(int between)
{
    QStringList names{ QStringLiteral("std::move(int&)") };
    for (int i = 0; i < between; ++i)
        names << QStringLiteral("QArrayDataPointer<QString>::f%1()").arg(i);
    names << QStringLiteral("QList<QString>::append(QString const&)") << QStringLiteral("work()");
    return names;
}

TEST(StackSamplesFormat, AboveTheApplicationsFunctionTheTopAndWhatItCalledAreKept)
{
    // Design 0152, D2.
    const QJsonArray modules{
        QJsonObject{ { QStringLiteral("name"), QStringLiteral("app") },
                     { QStringLiteral("path"), QStringLiteral("/home/me/app") } },
    };
    const auto fold = [&](const QStringList &names) {
        return namesIn(Detail::foldLibraryFrames(framesNamed(names), modules,
                                                 Detail::TopFrames::WhereAndCalled));
    };
    EXPECT_EQ(fold(downToWork(4) << QStringLiteral("main")).toStdString(),
              "std::move [4] QList<QString>::append work main");
    // A run of one is kept, and nothing above the application's function needs nothing.
    EXPECT_EQ(fold(downToWork(1)).toStdString(),
              "std::move QArrayDataPointer<QString>::f0 QList<QString>::append work");
    EXPECT_EQ(fold({ QStringLiteral("work()"), QStringLiteral("main") }).toStdString(),
              "work main");
    // The last of the top 16 frames is near, and the next isn't: the top five are kept too.
    EXPECT_EQ(fold(downToWork(13)).toStdString(), "std::move [13] QList<QString>::append work");
    EXPECT_EQ(fold(downToWork(14)).toStdString(),
              "std::move QArrayDataPointer<QString>::f0 QArrayDataPointer<QString>::f1 "
              "QArrayDataPointer<QString>::f2 QArrayDataPointer<QString>::f3 [10] "
              "QList<QString>::append work");
    // An application's notify() is under every event, and called nothing that matters.
    const QStringList inAnEvent{
        QStringLiteral("std::a()"),
        QStringLiteral("std::b()"),
        QStringLiteral("std::c()"),
        QStringLiteral("QObject::event(QEvent*)"),
        QStringLiteral("QApplication::notify(QObject*, QEvent*)"),
        QStringLiteral("App::notify(QObject*, QEvent*)"),
        QStringLiteral("QEventLoop::exec(QFlags<QEventLoop::ProcessEventsFlag>)"),
        QStringLiteral("main"),
    };
    EXPECT_TRUE(fold(inAnEvent).startsWith(QStringLiteral("std::a std::b std::c QObject::event")))
            << fold(inAnEvent).toStdString();
    // What is below the event loop called none of this: main() isn't what to look for.
    const QStringList inQt{
        QStringLiteral("std::a()"),
        QStringLiteral("std::b()"),
        QStringLiteral("std::c()"),
        QStringLiteral("std::d()"),
        QStringLiteral("std::e()"),
        QStringLiteral("std::f()"),
        QStringLiteral("QEventLoop::exec(QFlags<QEventLoop::ProcessEventsFlag>)"),
        QStringLiteral("main"),
    };
    EXPECT_FALSE(fold(inQt).contains(u'[')) << fold(inQt).toStdString();

    // Qt's inline code isn't the application's; a class named like Qt's may be, so it stays.
    EXPECT_EQ(fold({ QStringLiteral("std::a()"), QStringLiteral("QString::~QString()"),
                     QStringLiteral("QString::~QString()"), QStringLiteral("QList<int>::f()"),
                     QStringLiteral("work()") })
                      .toStdString(),
              "std::a [2] QList<int>::f work");
    EXPECT_EQ(fold({ QStringLiteral("operator new(unsigned long)"), QStringLiteral("std::a()"),
                     QStringLiteral("void qt_ptr_swap<int>(int*&, int*&)"),
                     QStringLiteral("QList<int>::f()"), QStringLiteral("work()") })
                      .toStdString(),
              "operator new [2] QList<int>::f work");
    EXPECT_EQ(fold({ QStringLiteral("std::a()"), QStringLiteral("std::b()"),
                     QStringLiteral("std::c()"), QStringLiteral("QMyView::refresh()"),
                     QStringLiteral("std::d()"), QStringLiteral("work()") })
                      .toStdString(),
              "std::a [2] QMyView::refresh std::d work");
    EXPECT_EQ(fold({ QStringLiteral("std::a()"), QStringLiteral("std::b()"),
                     QStringLiteral("std::c()"), QStringLiteral("std::d()"),
                     QStringLiteral("QMyView::refresh()") })
                      .toStdString(),
              "std::a [2] std::d QMyView::refresh");

    // A function without a name may be either's: one further down that has one is surer.
    const QJsonArray unnamed = framesNamed(
            { QStringLiteral("std::a()"), QStringLiteral("std::b()"), QStringLiteral("std::c()"),
              QString(), QStringLiteral("QList<int>::f()"), QStringLiteral("work()") });
    EXPECT_EQ(
            namesIn(Detail::foldLibraryFrames(unnamed, modules, Detail::TopFrames::WhereAndCalled))
                    .toStdString(),
            "std::a [2]  QList<int>::f work");

    // Folded again once names are known: the same, whichever way it was folded before.
    const auto again = [&](const QJsonArray &frames) {
        return namesIn(
                Detail::foldLibraryFrames(frames, modules, Detail::TopFrames::WhereAndCalled));
    };
    const QJsonArray once = Detail::foldLibraryFrames(framesNamed(downToWork(4)), modules,
                                                      Detail::TopFrames::WhereAndCalled);
    EXPECT_EQ(again(once), namesIn(once));
    const QJsonArray deep = Detail::foldLibraryFrames(framesNamed(downToWork(20)), modules,
                                                      Detail::TopFrames::WhereAndCalled);
    EXPECT_EQ(again(deep), namesIn(deep));
    QStringList painting(12, QStringLiteral("std::paint()"));
    painting << QStringLiteral("QEventLoop::exec()") << QStringLiteral("main");
    const QJsonArray five = Detail::foldLibraryFrames(framesNamed(painting), modules);
    EXPECT_EQ(again(five), namesIn(five)); // the event loop is in the folded run
}

TEST(StackSamplesFormat, PackagedLibrariesAreFoldedOnMacosToo)
{
    // Homebrew's aren't in the system's folders; a program that it installed isn't a library.
    const QJsonArray frames = framesNamed(QStringList(9, QStringLiteral("g_main_dispatch")));
    const auto folded = [&frames](const char *path) {
        const QJsonArray modules{ QJsonObject{
                { QStringLiteral("name"), QStringLiteral("x") },
                { QStringLiteral("path"), QLatin1StringView(path) } } };
        return Detail::foldLibraryFrames(frames, modules).size() == 5 + 1 + 1;
    };
    EXPECT_TRUE(folded("/opt/homebrew/Cellar/glib/2.86.3/lib/libglib-2.0.0.dylib"));
    EXPECT_TRUE(folded("/usr/local/opt/glib/lib/libglib-2.0.0.dylib"));
    EXPECT_FALSE(folded("/opt/homebrew/Cellar/tool/1.0/bin/tool"));
    EXPECT_FALSE(folded("/opt/mine/lib/libmine.dylib"));
}

TEST(StackSamplesFormat, ALibraryBuiltHereIsntFoldedInASystemFolder)
{
    // FrameNamer marks one that isn't stripped; Qt's and the compiler's are known by name.
    const QJsonArray frames = framesNamed(QStringList(9, QStringLiteral("Framework::work()")));
    const auto kept = [&frames](const char *name, bool own) {
        QJsonObject module{ { QStringLiteral("name"), QLatin1StringView(name) },
                            { QStringLiteral("path"),
                              QStringLiteral("/lib64/") + QLatin1StringView(name) } };
        if (own)
            module.insert(QStringLiteral("own"), true);
        return Detail::foldLibraryFrames(frames, { module }).size() == frames.size();
    };
    EXPECT_TRUE(kept("libframework.so.6", true));
    EXPECT_FALSE(kept("libframework.so.6", false));
    EXPECT_FALSE(kept("libQt6Widgets.so.6", true));
    EXPECT_FALSE(kept("libc.so.6", true));
    EXPECT_FALSE(kept("libasan.so.8", true));
}

TEST(StackSamplesFormat, LibraryFunctionsOutsideClassesArentTheApplications)
{
    // Seen above the application's functions in design 0152's stalls.
    const QJsonArray modules{
        QJsonObject{ { QStringLiteral("name"), QStringLiteral("app") },
                     { QStringLiteral("path"), QStringLiteral("/home/me/app") } },
    };
    const auto isFolded = [&modules](const char *name) {
        QStringList names{ QStringLiteral("work()") };
        names << QStringList(6, QLatin1StringView(name)) << QStringLiteral("main");
        return Detail::foldLibraryFrames(framesNamed(names), modules).size() < names.size();
    };
    for (const auto *name : {
                 "__gthread_mutex_lock(pthread_mutex_t*)",
                 "Qt::strong_ordering::strong_ordering(std::strong_ordering)",
                 "Qt::strong_ordering Qt::compareThreeWay<int, int, true, true>(int, int)",
                 "qHash(QString const&, unsigned long)",
                 "operator<=>(QString const&, QString const&)",
                 "operator==(QByteArray const&, char const* const&)",
                 "operator<<(QDebug, QString const&)",
                 "decltype(std::forward<int>(fp) < (fp0)) std::less<void>::operator()<int>(int&&)",
         }) {
        EXPECT_TRUE(isFolded(name)) << name;
    }
    for (const auto *name : {
                 "qHash(Row const&, unsigned long)",
                 "operator<=>(Row const&, Row const&)",
                 "operator==(QString const&, Row const&)",
                 "operator<<(QDebug, Row const&)",
                 "compareRows(QString const&, QString const&)",
                 "Row::operator=(Row&&)",
                 "decltype(std::declval<int>() < 1) Row::isLess<int>(int)",
         }) {
        EXPECT_FALSE(isFolded(name)) << name;
    }
}

TEST(StackSamplesFormat, AboveASharedRunTheSameFramesAreKept)
{
    // Design 0152, D2, with 0149's D1.
    const QJsonArray modules{
        QJsonObject{ { QStringLiteral("name"), QStringLiteral("app") },
                     { QStringLiteral("path"), QStringLiteral("/home/me/app") } },
    };
    QStringList seen; // each name is a place of its own
    const auto stack = [&seen](const QStringList &names) {
        QJsonArray frames = framesNamed(names);
        for (qsizetype i = 0; i < frames.size(); ++i) {
            if (!seen.contains(names.at(i)))
                seen << names.at(i);
            QJsonObject frame = frames.at(i).toObject();
            frame.insert(QStringLiteral("offset"), seen.indexOf(names.at(i)));
            frames.replace(i, frame);
        }
        return frames;
    };
    const QJsonArray before = stack(downToWork(4) << QStringLiteral("main"));
    const auto fold = [&](const QStringList &names) {
        return namesIn(Detail::foldSharedFrames(stack(names), before, modules));
    };
    // What was called is new, and then it is in the shared run.
    EXPECT_EQ(fold({ QStringLiteral("std::a()"), QStringLiteral("std::b()"),
                     QStringLiteral("std::c()"), QStringLiteral("QString::toLower()"),
                     QStringLiteral("work()"), QStringLiteral("main") })
                      .toStdString(),
              "std::a [2] QString::toLower <2>");
    EXPECT_EQ(fold({ QStringLiteral("std::a()"), QStringLiteral("std::b()"),
                     QStringLiteral("std::c()"),
                     QStringLiteral("QList<QString>::append(QString const&)"),
                     QStringLiteral("work()"), QStringLiteral("main") })
                      .toStdString(),
              "std::a [2] <3>");
    // The one before was cut higher up: what is below the shared run is folded as elsewhere.
    const QJsonArray cut = stack(downToWork(4));
    EXPECT_EQ(
            namesIn(Detail::foldSharedFrames(stack(downToWork(4) << QStringLiteral("QtPrivate::a()")
                                                                 << QStringLiteral("QtPrivate::b()")
                                                                 << QStringLiteral("main")
                                                                 << QStringLiteral("start")),
                                             cut, modules))
                    .toStdString(),
            "<7> [2] main start");
}

TEST(StackSamplesFormat, IdenticalSamplesAreOneEntry)
{
    // Design 0085: a run of samples with the same frames is one entry, counted.
    const QJsonArray stack = framesNamed({ QStringLiteral("Db::query()") });
    const QJsonArray other = framesNamed({ QStringLiteral("Db::connect()") });
    QJsonArray samples;
    QList<Detail::SampleKind> kinds;
    const auto add = [&](int atMs, const QJsonArray &frames) {
        Detail::StackSampler::appendSample(samples, kinds,
                                           QJsonObject{ { QStringLiteral("atMs"), atMs },
                                                        { QStringLiteral("frames"), frames } },
                                           Detail::SampleKind::Busy);
    };
    add(100, stack);
    add(200, stack);
    add(300, stack);
    add(400, other);
    add(500, stack);
    ASSERT_EQ(samples.size(), 3);
    EXPECT_EQ(kinds.size(), 3);
    const QJsonObject first = samples.at(0).toObject();
    EXPECT_EQ(first.value(QStringLiteral("atMs")).toInt(), 100);
    EXPECT_EQ(first.value(QStringLiteral("repeats")).toInt(), 3);
    EXPECT_EQ(first.value(QStringLiteral("lastAtMs")).toInt(), 300);
    EXPECT_FALSE(samples.at(1).toObject().contains(QStringLiteral("repeats")));

    Detail::StackSampler::Stall stall;
    stall.samples = samples;
    stall.kinds = kinds;
    EXPECT_EQ(stall.sampleCount(), 5);
    const QString text = Detail::formatSamples(
            samples,
            QJsonArray{ QJsonObject{ { QStringLiteral("name"), QStringLiteral("app") } } });
    EXPECT_TRUE(text.contains(QStringLiteral("at 100-300 ms (3 samples):"))) << text.toStdString();
}

namespace {

/// @brief A stack whose frames are at @p offsets in module 0, top first, with no names.
QJsonArray stackAt(const QList<int> &offsets)
{
    QJsonArray frames;
    for (const int offset : offsets) {
        frames.append(QJsonObject{ { QStringLiteral("module"), 0 },
                                   { QStringLiteral("offset"), offset } });
    }
    return frames;
}

/// @brief @p frames as text: each offset, and a run shared with the sample before as "<n>".
QString shapeOf(const QJsonArray &frames)
{
    QStringList shape;
    for (const auto &v : frames) {
        const QJsonObject frame = v.toObject();
        shape << (frame.value(QStringLiteral("asBefore")).toBool()
                          ? QStringLiteral("<%1>").arg(
                                    frame.value(QStringLiteral("folded")).toInt())
                          : QString::number(frame.value(QStringLiteral("offset")).toInt()));
    }
    return shape.join(u' ');
}

} // namespace

TEST(StackSamplesFormat, FramesSharedWithTheSampleBeforeAreFolded)
{
    // Design 0149, D1.
    const QJsonArray modules{ QJsonObject{ { QStringLiteral("name"), QStringLiteral("app") } } };
    const QJsonArray before = stackAt({ 1, 2, 3, 4, 5, 6 });
    const auto shape = [&](const QList<int> &offsets, const QJsonArray &previous) {
        return shapeOf(Detail::foldSharedFrames(stackAt(offsets), previous, modules));
    };
    EXPECT_EQ(shape({ 9, 8, 3, 4, 5, 6 }, before), QStringLiteral("9 8 <4>"));
    // One frame isn't worth an entry, and none shared leaves it whole.
    EXPECT_EQ(shape({ 9, 8, 7, 6 }, before), QStringLiteral("9 8 7 6"));
    EXPECT_EQ(shape({ 9, 8, 7 }, before), QStringLiteral("9 8 7"));
    // Alike in the middle only: not the same way down.
    EXPECT_EQ(shape({ 9, 3, 4, 8, 7 }, before), QStringLiteral("9 3 4 8 7"));
    // This one was cut higher up than the one before.
    EXPECT_EQ(shape({ 9, 8, 7, 3, 4, 5 }, before), QStringLiteral("9 8 7 <3>"));
    // The one before was: the frames below are new, and kept.
    EXPECT_EQ(shape({ 3, 4, 5, 6, 7, 8 }, before), QStringLiteral("<4> 7 8"));

    // The next sample is compared with a cut one's stack as far as it is known.
    const QJsonArray cut = Detail::withFramesBelow(stackAt({ 9, 8, 7, 3, 4 }), before);
    EXPECT_EQ(cut, stackAt({ 9, 8, 7, 3, 4, 5, 6 }));
    EXPECT_EQ(shape({ 3, 4, 5, 6 }, cut), QStringLiteral("<4>"));
    EXPECT_EQ(Detail::withFramesBelow(stackAt({ 9, 5, 6 }), before), stackAt({ 9, 5, 6 }));
    EXPECT_EQ(Detail::withFramesBelow(stackAt({ 9, 8 }), before), stackAt({ 9, 8 }));

    const QJsonArray samples{
        QJsonObject{ { QStringLiteral("atMs"), 100 }, { QStringLiteral("frames"), before } },
        QJsonObject{ { QStringLiteral("atMs"), 200 },
                     { QStringLiteral("frames"),
                       Detail::foldSharedFrames(stackAt({ 9, 8, 3, 4, 5, 6 }), before, modules) } },
    };
    EXPECT_TRUE(Detail::formatSamples(samples, modules)
                        .endsWith(QStringLiteral("  at 200 ms:\n    app+0x9\n    app+0x8\n"
                                                 "    ... 4 frames as before")))
            << Detail::formatSamples(samples, modules).toStdString();
    // Cut at the most frames shown, the last line is still what they share.
    EXPECT_TRUE(Detail::formatSamples(samples, modules, 1)
                        .endsWith(QStringLiteral("    app+0x9\n    ... 1 more frame(s)\n"
                                                 "    ... 4 frames as before")))
            << Detail::formatSamples(samples, modules, 1).toStdString();
}

TEST(StackSamplesFormat, FramesNamedLaterAreFoldedWithTheFoldedOnes)
{
    // Design 0149, D6: what `sonde symbolize` does once it has named a stripped frame.
    const QJsonArray modules{
        QJsonObject{ { QStringLiteral("name"), QStringLiteral("app") },
                     { QStringLiteral("path"), QStringLiteral("/home/me/app") } },
    };
    QJsonArray frames = framesNamed({ QStringLiteral("a()"), QStringLiteral("b()"),
                                      QStringLiteral("c()"), QStringLiteral("d()"),
                                      QStringLiteral("e()"), QStringLiteral("QtPrivate::call()") });
    frames.append(QJsonObject{
            { QStringLiteral("folded"), 17 },
            { QStringLiteral("modules"), QJsonArray{ QStringLiteral("libQt6Core.so.6") } } });
    frames.append(framesNamed({ QStringLiteral("std::invoke()") }).first());
    frames.append(framesNamed({ QStringLiteral("main") }).first());
    frames.append(
            QJsonObject{ { QStringLiteral("folded"), 40 }, { QStringLiteral("asBefore"), true } });
    const QJsonArray folded = Detail::foldLibraryFrames(frames, modules);
    ASSERT_EQ(folded.size(), 8);
    EXPECT_EQ(folded.at(5).toObject(),
              (QJsonObject{ { QStringLiteral("folded"), 19 },
                            { QStringLiteral("modules"),
                              QJsonArray{ QStringLiteral("app"),
                                          QStringLiteral("libQt6Core.so.6") } } }));
    EXPECT_EQ(folded.at(6).toObject().value(QStringLiteral("name")).toString(),
              QStringLiteral("main"));
    EXPECT_TRUE(folded.at(7).toObject().value(QStringLiteral("asBefore")).toBool());
}

TEST(StackSampleKind, MergedWaitingSamplesAreStillADelay)
{
    // A delay's samples are all the same wait: merged, they still make a delay, judged by
    // the first of them.
    const QJsonArray waiting =
            framesNamed({ QStringLiteral("mach_msg2_trap"),
                          QStringLiteral("QEventDispatcherUNIX::processEvents("
                                         "QFlags<QEventLoop::ProcessEventsFlag>)") });
    Detail::StackSampler::Stall stall;
    for (int at = 100; at <= 900; at += 100) {
        Detail::StackSampler::appendSample(
                stall.samples, stall.kinds,
                QJsonObject{ { QStringLiteral("atMs"), at },
                             { QStringLiteral("frames"), waiting },
                             { QStringLiteral("idle"), QStringLiteral("event loop") } },
                Detail::SampleKind::Waiting);
    }
    ASSERT_EQ(stall.samples.size(), 1);
    EXPECT_EQ(Detail::StackSampler::kindOf(stall, 1000), Detail::StackSampler::StallKind::Delay);
    EXPECT_EQ(Detail::StackSampler::kindOf(stall, std::nullopt),
              Detail::StackSampler::StallKind::Delay);
}

#if defined(Q_OS_LINUX)
namespace {
void applicationHandler(int /*signal*/) { }

/// @brief Puts applicationHandler() on @p sig until it goes, as an application's own.
class ApplicationHandler
{
public:
    /// @brief Installs it on @p sig.
    explicit ApplicationHandler(int sig) : m_sig(sig)
    {
        struct sigaction sa = { };
        sa.sa_handler = applicationHandler;
        sigemptyset(&sa.sa_mask);
        sigaction(m_sig, &sa, &m_previous);
    }
    /// @brief Puts back what was there.
    ~ApplicationHandler() { sigaction(m_sig, &m_previous, nullptr); }
    ApplicationHandler(const ApplicationHandler &) = delete;
    ApplicationHandler &operator=(const ApplicationHandler &) = delete;
    /// @brief Whether the application's handler is still on the signal.
    [[nodiscard]] bool stillThere() const
    {
        struct sigaction now = { };
        sigaction(m_sig, nullptr, &now);
        return now.sa_handler == &applicationHandler;
    }

private:
    int m_sig; ///< The signal.
    struct sigaction m_previous = { }; ///< What was on it before.
};
} // namespace

TEST_F(StackSamplesTest, SamplesUseASignalDebuggersLetThrough)
{
    // gdb passes SIGURG through without stopping, as it doesn't a real-time signal (0135).
    ASSERT_TRUE(server.listenLocal(name));
    const Event e = blockUntilSampled(700);
    ASSERT_FALSE(e.data.value(QStringLiteral("samples")).toArray().isEmpty())
            << e.message.toStdString();
    EXPECT_EQ(Detail::StackCapture::signalNumber(), SIGURG);
    EXPECT_TRUE(Detail::StackCapture::signalNote().isEmpty());
}

TEST_F(StackSamplesTest, AnApplicationHandlingSIGURGIsSampledWithAnotherSignal)
{
    // The application handles SIGURG: Sonde leaves it, samples with SIGRTMIN + 3, and says so.
    const ApplicationHandler urg(SIGURG);
    ASSERT_TRUE(server.listenLocal(name));
    const Event e = blockUntilSampled(700);
    ASSERT_FALSE(e.data.value(QStringLiteral("samples")).toArray().isEmpty())
            << e.message.toStdString();
    EXPECT_TRUE(urg.stillThere());
    EXPECT_EQ(Detail::StackCapture::signalNumber(), SIGRTMIN + 3);
    LocalClient c(name);
    c.initialize();
    const QString status = c.callToolText(QStringLiteral("app_status"));
    EXPECT_TRUE(status.contains(QStringLiteral("the application handles SIGURG, so stack "
                                               "samples use signal")))
            << status.toStdString();
}

TEST_F(StackSamplesTest, AnApplicationHandlerOnTheSignalIsLeftAlone)
{
    // The application handles both signals Sonde would use: Sonde takes over neither.
    const ApplicationHandler urg(SIGURG);
    const ApplicationHandler rt(SIGRTMIN + 3);
    ASSERT_TRUE(server.listenLocal(name));
    const Event e = blockAndReport(500);
    EXPECT_TRUE(urg.stillThere());
    EXPECT_TRUE(rt.stillThere());
    EXPECT_FALSE(e.data.contains(QStringLiteral("samples")));
    LocalClient c(name);
    c.initialize();
    EXPECT_TRUE(c.callToolText(QStringLiteral("app_status"))
                        .contains(QStringLiteral("already handles SIGURG and signal")));
}

TEST_F(StackSamplesTest, TheUsersSignalHasNoFallback)
{
    // SONDE_STACK_SAMPLES_SIGNAL names a signal the application handles: samples are off,
    // though SIGURG is free; the user chose.
    const int sig = SIGRTMIN + 4;
    const ApplicationHandler own(sig);
    qputenv("SONDE_STACK_SAMPLES_SIGNAL", QByteArray::number(sig));
    const auto unset = qScopeGuard([] { qunsetenv("SONDE_STACK_SAMPLES_SIGNAL"); });
    ASSERT_TRUE(server.listenLocal(name));
    const Event e = blockAndReport(500);
    EXPECT_TRUE(own.stillThere());
    EXPECT_FALSE(e.data.contains(QStringLiteral("samples")));
    LocalClient c(name);
    c.initialize();
    EXPECT_TRUE(c.callToolText(QStringLiteral("app_status"))
                        .contains(QStringLiteral("already handles signal %1").arg(sig)));
}
#endif

// --- Stalls while they last, and every thread (design 0061) ------------------------------

namespace {

/// @brief A thread that waits on @p mutex, which the main thread holds: the other half of a
///        deadlock, for as long as the main thread is blocked.
class WaitingThread : public QThread
{
public:
    /// @brief Waits on @p mutex once started.
    explicit WaitingThread(QMutex *mutex) : m_mutex(mutex) { }

protected:
    /// @brief Takes the mutex, and lets it go.
    void run() override { const QMutexLocker locker(m_mutex); }

private:
    QMutex *m_mutex; ///< Held by the main thread.
};

/// @brief The event of @p events reported while its stall lasted, or an empty one.
Event ongoingIn(const QList<Event> &events)
{
    const auto it = std::find_if(events.cbegin(), events.cend(), [](const Event &e) {
        return e.data.value(QStringLiteral("ongoing")).toBool();
    });
    return it == events.cend() ? Event() : *it;
}

/// @brief Whether this test runs under ThreadSanitizer, which delivers a signal to a thread
///        blocked in one of its interceptors (a lock's wait) only once the thread wakes.
[[maybe_unused]] constexpr bool kUnderThreadSanitizer =
#if defined(__SANITIZE_THREAD__)
        true;
#elif defined(__has_feature)
#  if __has_feature(thread_sanitizer)
        true;
#  else
        false;
#  endif
#else
        false;
#endif

/// @brief Whether @p event names any frame in Qt's own modules, of any thread. Linux and
///        macOS always do (Qt's functions are exported); Windows only with Qt's PDBs.
[[maybe_unused]] bool namesQtFrames(const Event &event)
{
    const QJsonArray modules = event.data.value(QStringLiteral("modules")).toArray();
    QList<QJsonArray> stacks;
    for (const auto &sample : event.data.value(QStringLiteral("samples")).toArray())
        stacks << sample.toObject().value(QStringLiteral("frames")).toArray();
    for (const auto &thread : event.data.value(QStringLiteral("threads")).toArray())
        stacks << thread.toObject().value(QStringLiteral("frames")).toArray();
    for (const QJsonArray &frames : std::as_const(stacks)) {
        for (const auto &f : frames) {
            const QJsonObject frame = f.toObject();
            const QString module = modules.at(frame.value(QStringLiteral("module")).toInt(-1))
                                           .toObject()
                                           .value(QStringLiteral("name"))
                                           .toString();
            if (module.contains(QLatin1String("Qt"))
                && !frame.value(QStringLiteral("name")).toString().isEmpty()) {
                return true;
            }
        }
    }
    return false;
}

/// @brief The thread named @p name in @p event's threads, or an empty object.
QJsonObject threadNamed(const Event &event, const QString &name)
{
    for (const auto &t : event.data.value(QStringLiteral("threads")).toArray()) {
        if (t.toObject().value(QStringLiteral("name")).toString() == name)
            return t.toObject();
    }
    return { };
}

} // namespace

TEST_F(StackSamplesTest, AStallThatLastsIsReportedWhileItLasts)
{
    stalls->setOngoingAfter(800ms);
    ASSERT_TRUE(server.listenLocal(name));
    ASSERT_TRUE(blockAndCollect(1800));
    const Event ongoing = ongoingIn(events);
    ASSERT_FALSE(ongoing.message.isEmpty()) << "no event while it lasted";
    EXPECT_GE(ongoing.data.value(QStringLiteral("blockedMs")).toInt(), 800);
    EXPECT_TRUE(ongoing.message.contains(QStringLiteral("and still is")))
            << ongoing.message.toStdString();
    const auto ended = std::find_if(events.cbegin(), events.cend(), [](const Event &e) {
        return !e.data.value(QStringLiteral("ongoing")).toBool();
    });
    ASSERT_NE(ended, events.cend());
    EXPECT_GE(ended->data.value(QStringLiteral("reportedAt")).toInt(), 800);
    EXPECT_GT(ended->data.value(QStringLiteral("blockedMs")).toInt(),
              ongoing.data.value(QStringLiteral("blockedMs")).toInt());
}

TEST_F(StackSamplesTest, AStallThatEndsWhileItsThreadsAreNamedIsStillReported)
{
    // Design 0172: naming the other threads' frames can outlast the stall. The stall still
    // lasted when they were captured, so the event while it lasted comes, before the one
    // that ends it. Naming is held back here, so the machine's speed doesn't matter.
    stalls->setOngoingAfter(800ms);
    Detail::StackSampler::setNamingDelayForTests(1500ms);
    const auto restore = qScopeGuard([] { Detail::StackSampler::setNamingDelayForTests(0ms); });
    ASSERT_TRUE(server.listenLocal(name));
    QThread idle; // a thread to name, which a process without a server thread may lack
    idle.setObjectName(QStringLiteral("sonde-idle"));
    idle.start();
    const bool collected = blockAndCollect(1800);
    idle.quit();
    idle.wait();
    ASSERT_TRUE(collected);
    const auto isOngoing = [](const Event &e) {
        return e.data.value(QStringLiteral("ongoing")).toBool();
    };
    const auto ongoing = std::find_if(events.cbegin(), events.cend(), isOngoing);
    ASSERT_NE(ongoing, events.cend()) << "no event while it lasted";
    const auto ended = std::find_if_not(events.cbegin(), events.cend(), isOngoing);
    ASSERT_NE(ended, events.cend());
    EXPECT_LT(ongoing, ended) << "the event that ends it came first";
    // As of the capture, while it lasted, not of when it was sent.
    const int blocked = ongoing->data.value(QStringLiteral("blockedMs")).toInt();
    EXPECT_GE(blocked, 800);
    EXPECT_LT(blocked, ended->data.value(QStringLiteral("blockedMs")).toInt());
    EXPECT_FALSE(ongoing->data.value(QStringLiteral("threads")).toArray().isEmpty());
}

TEST_F(StackSamplesTest, ADeadlockShowsTheOtherThreadWaiting)
{
    stalls->setOngoingAfter(800ms);
    ASSERT_TRUE(server.listenLocal(name));
    QMutex mutex;
    WaitingThread waiter(&mutex);
    waiter.setObjectName(QStringLiteral("sonde-waiter"));
    QThread idle;
    idle.setObjectName(QStringLiteral("sonde-idle"));
    idle.start();
    {
        const QMutexLocker locker(&mutex);
        waiter.start(); // it waits on the mutex for as long as this block lasts
        ASSERT_TRUE(blockAndCollect(1800));
    }
    waiter.wait();
    idle.quit();
    idle.wait();
    const Event ongoing = ongoingIn(events);
    ASSERT_FALSE(ongoing.message.isEmpty()) << "no event while it lasted";
    const QJsonObject waiting = threadNamed(ongoing, QStringLiteral("sonde-waiter"));
    ASSERT_FALSE(waiting.isEmpty()) << ongoing.message.toStdString();
#if defined(Q_OS_LINUX)
    if (kUnderThreadSanitizer) {
        // The signal waits until the thread wakes: it is listed, as not sampled, and why.
        EXPECT_TRUE(waiting.value(QStringLiteral("notSampled"))
                            .toString()
                            .contains(QStringLiteral("didn't take the signal")))
                << ongoing.message.toStdString();
    } else
#endif
    {
        EXPECT_FALSE(waiting.contains(QStringLiteral("notSampled")))
                << ongoing.message.toStdString();
        EXPECT_FALSE(waiting.contains(QStringLiteral("idle")));
        EXPECT_FALSE(waiting.value(QStringLiteral("frames")).toArray().isEmpty());
        EXPECT_TRUE(ongoing.message.contains(QStringLiteral("sonde-waiter (thread ")))
                << ongoing.message.toStdString();
    }
    // Folded as idle where Qt's frames are named: always on Linux and macOS, on Windows only
    // with Qt's PDBs. Else listed in full, not folded as something else.
    const QJsonObject idleThread = threadNamed(ongoing, QStringLiteral("sonde-idle"));
    ASSERT_FALSE(idleThread.isEmpty()) << ongoing.message.toStdString();
#if defined(Q_OS_WIN)
    const bool qtNamed = namesQtFrames(ongoing);
#else
    const bool qtNamed = true;
#endif
    EXPECT_EQ(idleThread.value(QStringLiteral("idle")).toString(),
              qtNamed ? QStringLiteral("event loop") : QString())
            << ongoing.message.toStdString();
}

TEST_F(StackSamplesTest, MainThreadSamplingLeavesTheOtherThreadsAlone)
{
    stalls->setOngoingAfter(800ms);
    server.setStackSampling(StackSampling::MainThread);
    ASSERT_TRUE(server.listenLocal(name));
    ASSERT_TRUE(blockAndCollect(1800));
    const Event ongoing = ongoingIn(events);
    ASSERT_FALSE(ongoing.message.isEmpty()) << "no event while it lasted";
    EXPECT_FALSE(ongoing.data.contains(QStringLiteral("threads")));
    EXPECT_FALSE(ongoing.data.value(QStringLiteral("samples")).toArray().isEmpty());
}

TEST(StallThreads, AnIdleThreadsFramesComeWhenAskedFor)
{
    // Design 0200: while a stall lasts, event_read gives an idle thread without its frames,
    // and with them for "stacks": "full"; a thread waiting in the test's own code keeps
    // them. app_status says where the main thread is in a line, with the stacks in its data.
    Server server(ServerThreading::WorkerThread);
    installStateTools(server);
    auto *stalls = new StallEventSource(300ms);
    stalls->setOngoingAfter(600ms);
    server.addEventSource(stalls);
    QThread idle;
    idle.setObjectName(QStringLiteral("sonde-idle"));
    idle.start();
    QMutex held;
    held.lock();
    WaitingThread waiter(&held);
    waiter.setObjectName(QStringLiteral("sonde-waiter"));
    const auto release = qScopeGuard([&] {
        held.unlock();
        waiter.wait();
        idle.quit();
        idle.wait();
    });
    const QString name = uniqueName(QStringLiteral("idleframes"));
    ASSERT_TRUE(server.listenLocal(name));
    waiter.start();
    QJsonObject folded;
    QJsonObject full;
    QJsonObject status;
    std::atomic<bool> done{ false };
    QString lastRead;
    // Reads while the main thread is frozen, from a thread of its own, as a client would; a
    // QThread, whose event dispatcher delivers the client's replies.
    const std::unique_ptr<QThread> reader(QThread::create([&] {
        const auto finish = qScopeGuard([&done] { done = true; });
        const QJsonArray fromStalls{ QStringLiteral("stalls") };
        const auto eventsOf = [](const QJsonObject &result) {
            return result.value(QStringLiteral("structuredContent"))
                    .toObject()
                    .value(QStringLiteral("events"))
                    .toArray();
        };
        LocalClient c(name);
        c.initialize();
        QElapsedTimer waited;
        waited.start();
        while (folded.isEmpty() && waited.elapsed() < 20000) {
            const QJsonObject result = c.callTool(QStringLiteral("event_read"),
                                                  { { QStringLiteral("sources"), fromStalls } });
            lastRead = QString::fromUtf8(QJsonDocument(result).toJson(QJsonDocument::Compact))
                               .left(600);
            const QJsonArray read = eventsOf(result);
            for (const auto &e : read) {
                const QJsonObject data = e.toObject().value(QStringLiteral("data")).toObject();
                if (data.value(QStringLiteral("ongoing")).toBool())
                    folded = e.toObject();
            }
            if (folded.isEmpty())
                std::this_thread::sleep_for(50ms);
        }
        if (folded.isEmpty())
            return;
        const qint64 sequence = folded.value(QStringLiteral("sequence")).toInteger();
        full = eventsOf(c.callTool(QStringLiteral("event_read"),
                                   { { QStringLiteral("sources"), fromStalls },
                                     { QStringLiteral("sinceSequence"), sequence - 1 },
                                     { QStringLiteral("limit"), 1 },
                                     { QStringLiteral("stacks"), QStringLiteral("full") } }))
                       .at(0)
                       .toObject();
        status = c.callTool(QStringLiteral("app_status"))
                         .value(QStringLiteral("structuredContent"))
                         .toObject();
    }));
    reader->start();
    Detail::freezeMainThreadUntilForTest([&done] { return done.load(); }, 30s);
    reader->wait();
    ASSERT_FALSE(folded.isEmpty()) << "no event while the stall lasted: " << lastRead.toStdString();
    const auto threadIn = [](const QJsonObject &data, const QString &called) {
        for (const auto &t : data.value(QStringLiteral("threads")).toArray()) {
            if (t.toObject().value(QStringLiteral("name")).toString() == called)
                return t.toObject();
        }
        return QJsonObject();
    };
    const QJsonObject data = folded.value(QStringLiteral("data")).toObject();
    const std::string message = folded.value(QStringLiteral("message")).toString().toStdString();
    const QJsonObject idleThread = threadIn(data, QStringLiteral("sonde-idle"));
    ASSERT_FALSE(idleThread.isEmpty()) << message;
    if (!idleThread.contains(QStringLiteral("idle")))
        GTEST_SKIP() << "Qt's frames aren't named here, so no thread is idle";
    EXPECT_FALSE(idleThread.contains(QStringLiteral("frames")));
    const QJsonObject idleFull =
            threadIn(full.value(QStringLiteral("data")).toObject(), QStringLiteral("sonde-idle"));
    EXPECT_FALSE(idleFull.value(QStringLiteral("frames")).toArray().isEmpty())
            << R"("stacks": "full" gives them)";
    const QJsonObject waiting = threadIn(data, QStringLiteral("sonde-waiter"));
    ASSERT_FALSE(waiting.isEmpty()) << message;
    if (!waiting.contains(QStringLiteral("notSampled"))) { // ThreadSanitizer holds the signal
        EXPECT_FALSE(waiting.contains(QStringLiteral("idle"))) << message;
        EXPECT_FALSE(waiting.value(QStringLiteral("frames")).toArray().isEmpty());
    }
    // app_status: a line for where the main thread is; the stacks in currentStall.
    const QString text = status.value(QStringLiteral("$message")).toString();
    EXPECT_TRUE(text.contains(QStringLiteral("Where the main thread is now, ")))
            << text.toStdString();
    EXPECT_TRUE(text.contains(QStringLiteral("in currentStall"))) << text.toStdString();
    EXPECT_FALSE(text.contains(QStringLiteral("Other threads"))) << text.toStdString();
    const QJsonObject current = status.value(QStringLiteral("currentStall")).toObject();
    EXPECT_FALSE(current.value(QStringLiteral("samples")).toArray().isEmpty());
    EXPECT_FALSE(
            threadIn(current, QStringLiteral("sonde-idle")).contains(QStringLiteral("frames")));
}

#if defined(Q_OS_LINUX)

namespace {

/// @brief A thread that runs until told to stop, optionally with Sonde's signal blocked.
class SpinningThread
{
public:
    explicit SpinningThread(bool blockSignal)
        : m_thread([this, blockSignal] {
              if (blockSignal) {
                  sigset_t set;
                  sigemptyset(&set);
                  sigaddset(&set, Detail::StackCapture::signalNumber());
                  pthread_sigmask(SIG_BLOCK, &set, nullptr);
              }
              m_tid.store(static_cast<pid_t>(syscall(SYS_gettid)));
              while (!m_stop.load())
                  std::this_thread::yield();
          })
    {
        while (m_tid.load() == 0)
            std::this_thread::yield();
    }
    ~SpinningThread()
    {
        m_stop.store(true);
        m_thread.join();
    }
    SpinningThread(const SpinningThread &) = delete;
    SpinningThread &operator=(const SpinningThread &) = delete;
    SpinningThread(SpinningThread &&) = delete;
    SpinningThread &operator=(SpinningThread &&) = delete;

    /// @brief The thread, as StackCapture::captureOther() takes it.
    Detail::StackCapture::OtherThread other() const
    {
        return { static_cast<quint64>(m_tid.load()), QStringLiteral("spinning"), 0 };
    }
    /// @brief Its id.
    pid_t tid() const { return m_tid.load(); }

private:
    std::atomic<pid_t> m_tid{ 0 };
    std::atomic<bool> m_stop{ false };
    std::thread m_thread;
};

/// @brief Installs Sonde's signal handler, as a stall source does, and leaves no target.
void installHandler()
{
    const QString why = Detail::StackCapture::prepare();
    ASSERT_TRUE(why.isEmpty()) << why.toStdString();
    Detail::StackCapture::release();
}

} // namespace

// Design 0090: a handler that never finishes turns sampling off; the sampler doesn't wait
// for it, and nothing is sampled again until the application restarts.
TEST(StackCaptureLinux, AStuckHandlerStopsSamplingInsteadOfHanging)
{
    installHandler();
    const SpinningThread thread(false);
    Detail::RawStack raw;
    Detail::StackCapture::holdHandlerForTest(true); // claims the request, then waits
    QElapsedTimer timer;
    timer.start();
    const QString stuck = Detail::StackCapture::captureOther(thread.other(), raw, 2s);
    const qint64 waited = timer.elapsed();
    EXPECT_TRUE(stuck.contains(QStringLiteral("stopped inside Sonde's signal handler")))
            << stuck.toStdString();
    EXPECT_FALSE(Detail::StackCapture::stopped().isEmpty());
    EXPECT_LT(waited, 2000 * 2) << "the sampler waited for the stuck handler";
    const QString after = Detail::StackCapture::captureOther(thread.other(), raw, 2s);
    EXPECT_TRUE(after.contains(QStringLiteral("stack samples are off"))) << after.toStdString();
    Detail::StackCapture::holdHandlerForTest(false);
    Detail::StackCapture::resumeSamplingForTest();
    EXPECT_TRUE(Detail::StackCapture::stopped().isEmpty());
    const QString again = Detail::StackCapture::captureOther(thread.other(), raw, 2s);
    EXPECT_TRUE(again.isEmpty()) << again.toStdString();
    EXPECT_GT(raw.count, 0);
}

// Designs 0061 and 0090: a signal that reaches a thread the request isn't for is ignored,
// so one thread's stack is never reported as another's.
TEST(StackCaptureLinux, AThreadThatBlocksTheSignalIsListedAtOnce)
{
    // Design 0173: as Mesa's threads do. No signal is sent, so the request doesn't wait out
    // its timeout, which is longer than the test's.
    installHandler();
    const SpinningThread blocking(true);
    Detail::RawStack raw;
    const QString why = Detail::StackCapture::captureOther(blocking.other(), raw, 600s);
    EXPECT_EQ(why, QStringLiteral("it blocks the signal"));
    // A thread that doesn't is still sampled.
    const SpinningThread other(false);
    const QString next = Detail::StackCapture::captureOther(other.other(), raw, 2s);
    EXPECT_TRUE(next.isEmpty()) << next.toStdString();
    EXPECT_GT(raw.count, 0);
}

TEST_F(StackSamplesTest, AStallListsAThreadThatBlocksTheSignal)
{
    stalls->setOngoingAfter(800ms);
    ASSERT_TRUE(server.listenLocal(name));
    const SpinningThread blocking(true);
    ASSERT_TRUE(blockAndCollect(1800));
    const Event ongoing = ongoingIn(events);
    ASSERT_FALSE(ongoing.message.isEmpty()) << "no event while it lasted";
    const auto threads = ongoing.data.value(QStringLiteral("threads")).toArray();
    const bool listed = std::any_of(threads.begin(), threads.end(), [&](const QJsonValue &t) {
        return t.toObject().value(QStringLiteral("id")).toVariant().toLongLong() == blocking.tid()
                && t.toObject().value(QStringLiteral("notSampled")).toString()
                == QLatin1StringView("it blocks the signal");
    });
    EXPECT_TRUE(listed) << ongoing.message.toStdString();
    EXPECT_TRUE(ongoing.message.contains(QStringLiteral("not sampled, as it blocks the signal")))
            << ongoing.message.toStdString();
}

TEST(StackCaptureLinux, ASignalToAnotherThreadIsIgnored)
{
    installHandler();
    // Signalled though it blocks the signal (design 0173), so the request times out.
    Detail::StackCapture::skipMaskCheckForTest(true);
    const auto restore = qScopeGuard([] { Detail::StackCapture::skipMaskCheckForTest(false); });
    const SpinningThread asked(true);
    const SpinningThread other(false);
    std::atomic<bool> done{ false };
    QString why;
    Detail::RawStack raw;
    std::thread sampler([&] {
        why = Detail::StackCapture::captureOther(asked.other(), raw, 300ms);
        done.store(true);
    });
    // While the request for `asked` waits, `other` is sent the same signal again and again.
    int sent = 0;
    while (!done.load()) {
        syscall(SYS_tgkill, getpid(), other.tid(), Detail::StackCapture::signalNumber());
        ++sent;
        std::this_thread::sleep_for(1ms);
    }
    sampler.join();
    EXPECT_GT(sent, 0);
    EXPECT_TRUE(why.contains(QStringLiteral("didn't take the signal"))) << why.toStdString();
    // The other thread's handler, which ran meanwhile, left the next request working.
    const QString next = Detail::StackCapture::captureOther(other.other(), raw, 2s);
    EXPECT_TRUE(next.isEmpty()) << next.toStdString();
    EXPECT_GT(raw.count, 0);
}

#endif

#if defined(Q_OS_MACOS) || defined(Q_OS_WIN) || defined(SONDE_EH_UNWIND)

namespace {

#  if defined(_MSC_VER)
#    define SONDE_TEST_NOINLINE __declspec(noinline)
#  else
#    define SONDE_TEST_NOINLINE __attribute__((noinline))
#  endif

/// @brief The system's id of the calling thread, as StackCapture::otherThreads() gives it.
quint64 currentThreadId()
{
#  if defined(Q_OS_WIN)
    return GetCurrentThreadId();
#  elif defined(Q_OS_LINUX)
    return static_cast<quint64>(syscall(SYS_gettid));
#  else
    quint64 id = 0;
    pthread_threadid_np(nullptr, &id);
    return id;
#  endif
}

/// @brief A thread @p depth calls deep, waiting there until it is destroyed.
class DeepThread
{
public:
    explicit DeepThread(int depth) : m_thread([this, depth] { recurse(depth); })
    {
        while (m_id.load() == 0)
            std::this_thread::yield();
    }
    ~DeepThread()
    {
        m_stop.store(true);
        m_thread.join();
    }
    DeepThread(const DeepThread &) = delete;
    DeepThread &operator=(const DeepThread &) = delete;

    /// @brief Its id.
    quint64 id() const { return m_id.load(); }
#  if defined(Q_OS_LINUX)
    /// @brief The thread's own backtrace(), taken where it waits, innermost first.
    const std::vector<void *> &ownBacktrace() const { return m_backtrace; }
#  endif

private:
    /// @brief Calls itself @p depth times, then waits; not a tail call, so every level
    ///        is a frame.
    SONDE_TEST_NOINLINE int recurse(int depth)
    {
        if (depth == 0) {
#  if defined(Q_OS_LINUX)
            m_backtrace.resize(Detail::RawStack::kCapacity);
            m_backtrace.resize(static_cast<std::size_t>(
                    backtrace(m_backtrace.data(), static_cast<int>(m_backtrace.size()))));
#  endif
            m_id.store(currentThreadId());
            while (!m_stop.load())
                std::this_thread::yield();
            return 0;
        }
        const volatile int kept = depth;
        return recurse(depth - 1) + kept;
    }

#  if defined(Q_OS_LINUX)
    std::vector<void *> m_backtrace; ///< Set before m_id.
#  endif
    std::atomic<quint64> m_id{ 0 }; ///< Set once it is deep.
    std::atomic<bool> m_stop{ false }; ///< Tells it to return.
    std::thread m_thread; ///< The thread (last: it uses the others).
};

} // namespace

// Designs 0090 and 0093: Windows and Linux unwind a copy of the stack; a deep one still
// gives a full sample.
TEST(StackCaptureOther, ADeepStackGivesAFullSample)
{
#  if defined(Q_OS_LINUX)
    installHandler(); // what a stall source does first
#  endif
    const DeepThread deep(200);
    QList<Detail::StackCapture::OtherThread> threads = Detail::StackCapture::otherThreads(512);
    const auto it = std::find_if(threads.cbegin(), threads.cend(),
                                 [&deep](const auto &t) { return t.id == deep.id(); });
    ASSERT_NE(it, threads.cend()) << "the deep thread isn't listed";
    Detail::RawStack raw;
    const QString error = Detail::StackCapture::captureOther(*it, raw, 2s);
    Detail::StackCapture::release(threads);
    EXPECT_TRUE(error.isEmpty()) << error.toStdString();
    EXPECT_EQ(raw.count, Detail::RawStack::kCapacity);
}

#endif

#if defined(SONDE_EH_UNWIND)

// Design 0093: unwinding the copy gives the frames the thread's own backtrace() gives,
// from the deepest call of the recursion down to the bottom of the stack.
TEST(StackCaptureLinux, ASampleHasTheFramesOfTheThreadsOwnBacktrace)
{
    installHandler();
    const DeepThread deep(20);
    const Detail::StackCapture::OtherThread thread{ deep.id(), QStringLiteral("deep"), 0 };
    Detail::RawStack raw;
    const QString error = Detail::StackCapture::captureOther(thread, raw, 2s);
    ASSERT_TRUE(error.isEmpty()) << error.toStdString();
    std::vector<quintptr> own;
    for (void *pc : deep.ownBacktrace())
        own.push_back(reinterpret_cast<quintptr>(pc));
    const std::vector<quintptr> sampled(raw.pcs.begin(), raw.pcs.begin() + raw.count);
    // Above the recursion the two differ: the sample has the wait (yield() and below),
    // backtrace() its own call (and ThreadSanitizer's interceptor of it). From the first
    // return into the recursion, which repeats once for each level, they are the same.
    quintptr recursion = 0;
    for (const quintptr pc : own) {
        if (std::count(own.cbegin(), own.cend(), pc) >= 19)
            recursion = pc;
    }
    ASSERT_NE(recursion, 0U) << "backtrace() didn't see the recursion";
    const auto fromRecursion = [recursion](const std::vector<quintptr> &frames) {
        return std::vector<quintptr>(std::find(frames.cbegin(), frames.cend(), recursion),
                                     frames.cend());
    };
    EXPECT_EQ(fromRecursion(sampled), fromRecursion(own));
}

namespace {

extern "C" void __register_frame(void *); // NOLINT: libgcc's, as LLVM's JIT calls it
extern "C" void __deregister_frame(void *); // NOLINT

/// @brief A copy of the start of this program's `.eh_frame`, to its first FDE, with a
///        terminator: unwind information for one function, as a JIT registers it. (All of
///        it would make each registration mostly a walk of thousands of entries, outside
///        libgcc's lock.)
std::vector<unsigned char> copyOfOwnFrames()
{
    const unsigned char *frames = nullptr;
    dl_iterate_phdr(
            [](dl_phdr_info *info, std::size_t, void *data) {
                if (info->dlpi_name != nullptr && info->dlpi_name[0] != 0)
                    return 0; // the program itself only
                for (int i = 0; i < info->dlpi_phnum; ++i) {
                    if (info->dlpi_phdr[i].p_type != PT_GNU_EH_FRAME)
                        continue;
                    // NOLINTNEXTLINE(performance-no-int-to-ptr)
                    const auto *header = reinterpret_cast<const unsigned char *>(
                            info->dlpi_addr + info->dlpi_phdr[i].p_vaddr);
                    if (header[1] != 0x1b) // eh_frame_ptr: pc-relative, signed 4 bytes
                        return 0;
                    qint32 offset = 0;
                    std::memcpy(&offset, header + 4, 4);
                    *static_cast<const unsigned char **>(data) = header + 4 + offset;
                    return 1;
                }
                return 0;
            },
            static_cast<void *>(&frames));
    if (frames == nullptr)
        return { };
    // Records up to and including the first FDE (an id other than 0), so the FDE's
    // offset back to its CIE holds in the copy.
    const unsigned char *end = frames;
    for (;;) {
        quint32 length = 0;
        std::memcpy(&length, end, 4);
        if (length == 0)
            break;
        quint32 id = 0;
        std::memcpy(&id, end + 4, 4);
        end += 4 + length;
        if (id != 0)
            break;
    }
    std::vector<unsigned char> copy(frames, end);
    copy.resize(copy.size() + 4); // the terminator
    return copy;
}

} // namespace

// Design 0093: a thread registering frames with libgcc, as Mesa's llvmpipe does for each
// shader, is sampled again and again; unwinding in the handler hung or crashed it within
// tens of samples. Every sample is taken, and the thread goes on registering.
TEST(StackCaptureLinux, SamplesOfAThreadRegisteringFramesAllComplete)
{
    installHandler();
    // Kept past the test: a registrar stuck in the handler never returns to free it.
    static std::vector<unsigned char> frames = copyOfOwnFrames();
    ASSERT_FALSE(frames.empty()) << "this program has no .eh_frame";
    // Shared with the registrar, which outlives the test if it gets stuck.
    struct Shared
    {
        std::atomic<pid_t> tid{ 0 };
        std::atomic<bool> stop{ false };
        std::atomic<quint64> registrations{ 0 };
    };
    const auto shared = std::make_shared<Shared>();
    std::thread registrar([shared] {
        shared->tid.store(static_cast<pid_t>(syscall(SYS_gettid)));
        while (!shared->stop.load()) {
            __register_frame(frames.data());
            __deregister_frame(frames.data());
            shared->registrations.fetch_add(1);
        }
    });
    while (shared->tid.load() == 0)
        std::this_thread::yield();
    const Detail::StackCapture::OtherThread thread{ static_cast<quint64>(shared->tid.load()),
                                                    QStringLiteral("registrar"), 0 };
    int taken = 0;
    QString error;
    Detail::RawStack raw;
    for (int i = 0; i < 2000 && error.isEmpty(); ++i) {
        error = Detail::StackCapture::captureOther(thread, raw, 2s);
        taken += error.isEmpty() && raw.count > 0 ? 1 : 0;
    }
    shared->stop.store(true);
    if (!Detail::StackCapture::stopped().isEmpty()) {
        registrar.detach(); // stuck in the handler for good: it can't be joined
        FAIL() << "the registering thread stopped inside the signal handler: "
               << error.toStdString();
    }
    registrar.join();
    EXPECT_TRUE(error.isEmpty()) << error.toStdString();
    EXPECT_EQ(taken, 2000);
    EXPECT_GT(shared->registrations.load(), 0U);
}

// Design 0093: a copy that is nonsense ends the sample; it never reads outside the copy.
TEST(StackCaptureLinux, UnwindingNonsenseEndsTheSample)
{
    // NOLINTNEXTLINE(cert-msc32-c, cert-msc51-cpp, bugprone-random-generator-seed): repeatable
    std::mt19937_64 random(93);
    std::vector<quintptr> words(4096);
    for (int round = 0; round < 2000; ++round) {
        for (quintptr &w : words)
            w = random();
        // Some words point into the copy, some at code, as on a real stack.
        const auto base = reinterpret_cast<quintptr>(words.data());
        for (std::size_t i = 0; i < words.size(); i += 3)
            words.at(i) = base + (random() % (words.size() * sizeof(quintptr)));
        for (std::size_t i = 1; i < words.size(); i += 5)
            words.at(i) = reinterpret_cast<quintptr>(&installHandler) + random() % 4096;
        Detail::EhUnwind::Registers regs;
        for (quintptr &r : regs.values)
            r = words.at(random() % words.size());
        regs.values.at(Detail::EhUnwind::kStackPointer) = base + 8 * (random() % 64);
        regs.pc = words.at(random() % words.size());
        Detail::RawStack raw;
        Detail::EhUnwind::unwind(regs,
                                 { base, reinterpret_cast<const unsigned char *>(words.data()),
                                   words.size() * sizeof(quintptr) },
                                 raw);
        ASSERT_GE(raw.count, 1);
        ASSERT_LE(raw.count, Detail::RawStack::kCapacity);
    }
}

#endif
