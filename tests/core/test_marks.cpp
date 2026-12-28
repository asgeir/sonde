// Timing marks (design 0068): taken from many threads without waiting, read in order with
// their thread's name, cut when too long, and the oldest lost, and counted, when a
// thread's ring is full.

#include <sonde/introspectiontools.h>
#include <sonde/marks.h>
#include <sonde/server.h>
#include <sonde/threadport.h>

#include "marks_p.h"
#include "testsupport.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QDeadlineTimer>
#include <QtCore/QJsonArray>

#include <gtest/gtest.h>

#include <atomic>
#include <limits>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <vector>

using namespace Sonde;
using namespace SondeTest;
using Detail::readMarks;

namespace {

/// @brief The number the next mark will have.
std::uint64_t nextMark()
{
    return readMarks(std::numeric_limits<std::uint64_t>::max()).last + 1;
}

TEST(Marks, AreReadInOrderWithTheirThread)
{
    const std::uint64_t from = nextMark();
    std::thread([] {
        const ThreadPort port("marking-thread");
        mark("command.sent", "c-1");
        mark("command.sent", std::uint64_t{ 42 });
        mark("command.applied", "c-1");
    }).join();

    const Detail::MarkBatch batch = readMarks(from);
    ASSERT_EQ(batch.marks.size(), 3U);
    EXPECT_EQ(batch.complete, from + 3);
    EXPECT_EQ(batch.marks.at(0).name, "command.sent");
    EXPECT_EQ(batch.marks.at(0).id, "c-1");
    EXPECT_EQ(batch.marks.at(1).id, "42");
    EXPECT_EQ(batch.marks.at(2).name, "command.applied");
    for (const auto &m : batch.marks) {
        EXPECT_EQ(m.thread, "marking-thread");
        EXPECT_FALSE(m.cut);
    }
    EXPECT_LE(batch.marks.at(0).ns, batch.marks.at(1).ns);
    EXPECT_LE(batch.marks.at(1).ns, batch.marks.at(2).ns);
    EXPECT_EQ(batch.marks.at(1).number, batch.marks.at(0).number + 1);
}

TEST(Marks, LongNamesAndIdsAreCutAndSaySo)
{
    const std::uint64_t from = nextMark();
    const std::string name(50, 'n');
    const std::string id(60, 'i');
    std::thread([&] { mark(name, id); }).join();

    const Detail::MarkBatch batch = readMarks(from);
    ASSERT_EQ(batch.marks.size(), 1U);
    EXPECT_EQ(batch.marks.at(0).name, std::string(32, 'n'));
    EXPECT_EQ(batch.marks.at(0).id, std::string(40, 'i'));
    EXPECT_TRUE(batch.marks.at(0).cut);
}

TEST(Marks, AFullRingLosesTheOldest)
{
    const std::uint64_t from = nextMark();
    setMarkCapacity(64);
    std::thread([] {
        for (std::uint64_t i = 0; i < 200; ++i)
            mark("tick", i);
    }).join();
    setMarkCapacity(8192);

    const Detail::MarkBatch batch = readMarks(from);
    EXPECT_EQ(batch.complete, from + 200);
    ASSERT_EQ(batch.marks.size(), 64U);
    EXPECT_EQ(batch.marks.front().id, "136");
    EXPECT_EQ(batch.marks.back().id, "199");
}

TEST(Marks, SondeMarkCapacityTakesAWholeNumberFrom64ToAMillionOrSo)
{
    EXPECT_EQ(Detail::markCapacityFrom("100000"), std::optional<std::size_t>(100000));
    EXPECT_EQ(Detail::markCapacityFrom("64"), std::optional<std::size_t>(64));
    EXPECT_EQ(Detail::markCapacityFrom("1048576"), std::optional<std::size_t>(1048576));
    // Too large to make, for every thread that marks: a typo mustn't end the application.
    for (const char *bad : { "63", "", "lots", "100k", "-5", " 100", "1048577", "10000000000",
                             "99999999999999999999" })
        EXPECT_FALSE(Detail::markCapacityFrom(bad).has_value()) << bad;
    EXPECT_FALSE(Detail::markCapacityFrom(nullptr).has_value());
}

// Many threads mark while a reader reads: every mark is read whole or counted as lost,
// and none is read twice or torn (its id names its thread and its place).
TEST(Marks, AreReadWholeWhileManyThreadsMark)
{
    constexpr int kThreads = 8;
    constexpr int kEach = 20000; // more than a ring holds, so some are lost
    std::uint64_t cursor = nextMark();
    const std::uint64_t first = cursor;
    std::atomic<int> running{ kThreads };
    std::vector<std::thread> threads;
    threads.reserve(kThreads);
    for (int t = 0; t < kThreads; ++t) {
        threads.emplace_back([t, &running] {
            const std::string name = "writer." + std::to_string(t);
            for (int i = 0; i < kEach; ++i)
                mark(name, std::to_string(t) + ":" + std::to_string(i));
            --running;
        });
    }

    std::set<std::uint64_t> seen;
    std::uint64_t read = 0;
    const auto check = [&](const Detail::MarkBatch &batch) {
        for (const auto &m : batch.marks) {
            ASSERT_TRUE(seen.insert(m.number).second) << "read twice: " << m.number;
            const std::string t = m.name.substr(std::string("writer.").size());
            ASSERT_EQ(m.id.substr(0, m.id.find(':')), t) << m.name << " " << m.id;
            ++read;
        }
        cursor = batch.complete;
    };
    while (running > 0)
        check(readMarks(cursor));
    for (auto &thread : threads)
        thread.join();
    check(readMarks(cursor));

    const std::uint64_t total = std::uint64_t{ kThreads } * kEach;
    EXPECT_EQ(cursor, first + total);
    EXPECT_LE(read, total);
    EXPECT_GT(read, 0U);
}

TEST(Marks, SayWhichClockTheyAreOn)
{
    const std::string clock = Detail::markClock();
#if defined(__linux__)
    EXPECT_EQ(clock.rfind("linux boot=", 0), 0U) << clock;
    EXPECT_NE(clock.find(" timens="), std::string::npos) << clock;
#elif defined(__APPLE__)
    EXPECT_EQ(clock.rfind("macos boot=", 0), 0U) << clock;
#elif defined(_WIN32)
    EXPECT_EQ(clock.rfind("windows boot=", 0), 0U) << clock;
#endif
    EXPECT_EQ(clock.find("unknown"), std::string::npos) << clock;
}

// mark_read is listed once the process has taken a mark (marks are per process, so in
// this test binary there may be some already), and reads after a cursor, by name.
TEST(Marks, MarkReadReadsAfterACursorByName)
{
    Server server;
    installIntrospectionTools(server);
    const QString name = uniqueName(QStringLiteral("marks"));
    ASSERT_TRUE(server.listenLocal(name));
    LocalClient client(name);
    client.initialize();

    const std::uint64_t from = nextMark();
    std::thread([] {
        const ThreadPort port("reader-test");
        mark("client.send", "a");
        mark("server.received", "a");
        mark("client.send", "b");
    }).join();
    const QDeadlineTimer deadline(5000);
    while (!server.hasTool(QStringLiteral("mark_read")) && !deadline.hasExpired())
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
    ASSERT_TRUE(server.hasTool(QStringLiteral("mark_read")));

    const auto after = static_cast<qint64>(from - 1);
    QJsonObject r =
            client.callTool(QStringLiteral("mark_read"), { { QStringLiteral("after"), after } })
                    .value(QStringLiteral("structuredContent"))
                    .toObject();
    QJsonArray marks = r.value(QStringLiteral("marks")).toArray();
    ASSERT_EQ(marks.size(), 3);
    EXPECT_EQ(marks.at(0).toArray(), (QJsonArray{ 0, "client.send", "a", "reader-test" }));
    EXPECT_EQ(marks.at(1).toArray().at(1).toString(), QStringLiteral("server.received"));
    EXPECT_GE(marks.at(1).toArray().at(0).toInteger(), 0);
    EXPECT_EQ(r.value(QStringLiteral("next")).toInteger(), after + 3);
    EXPECT_FALSE(r.contains(QStringLiteral("lost")));
    EXPECT_FALSE(r.value(QStringLiteral("baseNs")).toString().isEmpty());
    EXPECT_FALSE(r.value(QStringLiteral("clock")).toString().isEmpty());

    // By name, one at a time: the cursor stops after the mark returned.
    r = client.callTool(QStringLiteral("mark_read"),
                        { { QStringLiteral("after"), after },
                          { QStringLiteral("names"), QJsonArray{ "client.*" } },
                          { QStringLiteral("limit"), 1 } })
                .value(QStringLiteral("structuredContent"))
                .toObject();
    marks = r.value(QStringLiteral("marks")).toArray();
    ASSERT_EQ(marks.size(), 1);
    EXPECT_EQ(marks.at(0).toArray().at(2).toString(), QStringLiteral("a"));
    EXPECT_EQ(r.value(QStringLiteral("next")).toInteger(), after + 1);
    r = client.callTool(QStringLiteral("mark_read"),
                        { { QStringLiteral("after"), after + 1 },
                          { QStringLiteral("names"), QJsonArray{ "client.*" } } })
                .value(QStringLiteral("structuredContent"))
                .toObject();
    marks = r.value(QStringLiteral("marks")).toArray();
    ASSERT_EQ(marks.size(), 1);
    EXPECT_EQ(marks.at(0).toArray().at(2).toString(), QStringLiteral("b"));
}

} // namespace

namespace {

/// @brief Takes a mark from its destructor: made on a thread before that thread's first
///        mark, it is destroyed after the thread's ring was given back, where the ring is
///        made at its first use.
struct MarksAsItEnds
{
    MarksAsItEnds() = default;
    MarksAsItEnds(const MarksAsItEnds &) = delete;
    MarksAsItEnds &operator=(const MarksAsItEnds &) = delete;
    ~MarksAsItEnds() { mark("thread.ending", "late"); }
    bool made = true; ///< Read to make it, on the thread.
};

} // namespace

TEST(Marks, AMarkTakenAsItsThreadEndsIsDropped)
{
    const std::uint64_t from = nextMark();
    std::thread([] {
        thread_local const MarksAsItEnds ending; // made before the ring, so destroyed after it
        EXPECT_TRUE(ending.made);
        mark("thread.working", "1");
    }).join();
    // Another thread may take the ring given back: its marks are its own, whole.
    std::thread([] {
        for (int i = 0; i < 10; ++i)
            mark("next.thread", static_cast<std::uint64_t>(i));
    }).join();

    const Detail::MarkBatch batch = readMarks(from);
#ifdef _MSC_VER
    // MSVC makes a module's thread_locals as the thread starts, so the ring is made before
    // `ending` and outlives it: the late mark goes into a ring still the thread's own.
    constexpr std::size_t late = 1;
#else
    // GCC and Clang make the ring at its first use, after `ending`, so it is gone first.
    constexpr std::size_t late = 0;
#endif
    ASSERT_EQ(batch.marks.size(), 11U + late);
    EXPECT_EQ(batch.marks.at(0).name, "thread.working");
    if (late == 1) {
        EXPECT_EQ(batch.marks.at(1).name, "thread.ending");
    }
    for (std::size_t i = 1 + late; i < batch.marks.size(); ++i) {
        EXPECT_EQ(batch.marks.at(i).name, "next.thread");
        EXPECT_EQ(batch.marks.at(i).id, std::to_string(i - 1 - late));
    }
}

// Design 0166: a read from the start says the rings kept only the latest; only a reader
// that falls behind its own cursor is told it lost marks.
TEST(Marks, OnlyAReaderThatFellBehindLosesMarks)
{
    Server server;
    installIntrospectionTools(server);
    const QString name = uniqueName(QStringLiteral("marks-lost"));
    ASSERT_TRUE(server.listenLocal(name));
    LocalClient client(name);
    client.initialize();
    const auto burst = [] {
        setMarkCapacity(64);
        std::thread([] {
            for (std::uint64_t i = 0; i < 200; ++i)
                mark("burst", i);
        }).join();
        setMarkCapacity(8192);
    };
    burst();
    const QDeadlineTimer deadline(5000);
    while (!server.hasTool(QStringLiteral("mark_read")) && !deadline.hasExpired())
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
    ASSERT_TRUE(server.hasTool(QStringLiteral("mark_read")));
    const auto read = [&](qint64 after) {
        return client.callTool(QStringLiteral("mark_read"),
                               { { QStringLiteral("after"), after },
                                 { QStringLiteral("names"), QJsonArray{ "burst" } } });
    };

    // From the start: the 136 the ring couldn't keep were overwritten, not lost.
    QJsonObject r = read(0);
    QJsonObject out = r.value(QStringLiteral("structuredContent")).toObject();
    EXPECT_FALSE(out.contains(QStringLiteral("lost")));
    EXPECT_GE(out.value(QStringLiteral("overwritten")).toInteger(), 136);
    EXPECT_TRUE(resultText(r).contains(QStringLiteral("The rings keep each thread's latest 8192 "
                                                      "marks;")))
            << resultText(r).toStdString();

    // From a cursor, the reader fell behind: those it missed are lost.
    const qint64 cursor = out.value(QStringLiteral("next")).toInteger();
    burst();
    r = read(cursor);
    out = r.value(QStringLiteral("structuredContent")).toObject();
    EXPECT_EQ(out.value(QStringLiteral("lost")).toInteger(), 136);
    EXPECT_FALSE(out.contains(QStringLiteral("overwritten")));
    EXPECT_EQ(out.value(QStringLiteral("marks")).toArray().size(), 64);
    EXPECT_TRUE(resultText(r).contains(QStringLiteral("Read more often, or raise "
                                                      "SONDE_MARK_CAPACITY.")))
            << resultText(r).toStdString();
}

TEST(Marks, MarkReadTakesACursorFromAnEarlierRunAsTheStart)
{
    Server server;
    installIntrospectionTools(server);
    const QString name = uniqueName(QStringLiteral("marks"));
    ASSERT_TRUE(server.listenLocal(name));
    LocalClient client(name);
    client.initialize();
    mark("restart.test", "1");
    const QDeadlineTimer deadline(5000);
    while (!server.hasTool(QStringLiteral("mark_read")) && !deadline.hasExpired())
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
    ASSERT_TRUE(server.hasTool(QStringLiteral("mark_read")));

    // A cursor from a run that had taken more marks than this one has.
    const auto last = static_cast<qint64>(nextMark() - 1);
    const QJsonObject r =
            client.callTool(QStringLiteral("mark_read"),
                            { { QStringLiteral("after"), last + 1000 },
                              { QStringLiteral("names"), QJsonArray{ "restart.test" } } })
                    .value(QStringLiteral("structuredContent"))
                    .toObject();
    // Read as from the start of this run: what was lost is what is lost from there (marks
    // earlier tests in this process took may have been overwritten), not the cursor's gap.
    const QJsonObject fromStart =
            client.callTool(QStringLiteral("mark_read"),
                            { { QStringLiteral("after"), 0 },
                              { QStringLiteral("names"), QJsonArray{ "restart.test" } } })
                    .value(QStringLiteral("structuredContent"))
                    .toObject();
    EXPECT_TRUE(r.value(QStringLiteral("restarted")).toBool());
    EXPECT_EQ(r.value(QStringLiteral("next")).toInteger(), last);
    // Both from the start: older marks are overwritten, not lost (design 0166).
    EXPECT_FALSE(r.contains(QStringLiteral("lost")));
    EXPECT_EQ(r.value(QStringLiteral("overwritten")).toInteger(),
              fromStart.value(QStringLiteral("overwritten")).toInteger());
    EXPECT_EQ(r.value(QStringLiteral("marks")).toArray().size(), 1);
}
