// The relay between the application's output and its log (design 0128): it reads on while
// a write waits on the disk, up to its limit, and loses nothing.

#include "relay.h"

#include <QtCore/QByteArray>
#include <QtCore/QDeadlineTimer>
#include <QtCore/QList>

#include <atomic>
#include <condition_variable>
#include <cstring>
#include <mutex>
#include <thread>

#include <gtest/gtest.h>

using Sonde::Cli::relay;

namespace {

/// @brief A source of @p count chunks of @p size bytes, each filled with its number, for
///        relay()'s read.
class Source
{
public:
    /// @brief @p count chunks of @p size bytes.
    Source(int count, qint64 size) : m_count(count), m_size(size) { }

    /// @brief relay()'s read: the next chunk, or 0 after the last.
    qint64 read(char *buffer, qint64 room)
    {
        const int index = m_reads.fetch_add(1);
        if (index >= m_count)
            return 0;
        const qint64 n = qMin(room, m_size);
        std::memset(buffer, 'a' + (index % 26), static_cast<size_t>(n));
        return n;
    }

    /// @brief All of it, as relay() should have written it.
    QByteArray expected() const
    {
        QByteArray all;
        for (int i = 0; i < m_count; ++i)
            all += QByteArray(m_size, static_cast<char>('a' + (i % 26)));
        return all;
    }

    /// @brief How many times read() was called.
    int reads() const { return m_reads.load(); }

private:
    int m_count; ///< How many chunks.
    qint64 m_size; ///< Each chunk's size.
    std::atomic<int> m_reads{ 0 }; ///< How many times read() was called.
};

} // namespace

TEST(Relay, WritesEveryReadInOrder)
{
    Source source(1000, 37);
    QByteArray written;
    int writes = 0;
    relay([&source](char *b, qint64 n) { return source.read(b, n); },
          [&written, &writes](const QByteArray &chunk) {
              written += chunk;
              ++writes;
          });
    EXPECT_EQ(written, source.expected());
    EXPECT_EQ(writes, 1000); // each read as it came, not batched (D4)
}

TEST(Relay, ReadsOnWhileAWriteWaitsUpToItsLimit)
{
    // A write that doesn't return, as on a disk that doesn't answer: reading goes on until
    // the limit is held, then waits, and nothing is lost.
    constexpr qint64 kChunk = 1024;
    constexpr qsizetype kLimit = 10 * kChunk;
    Source source(40, kChunk);
    std::atomic<bool> released{ false };
    std::atomic<bool> readPastTheLimit{ false };
    std::mutex mutex;
    std::condition_variable release;
    QByteArray written;
    std::thread running([&] {
        relay(
                [&](char *b, qint64 n) {
                    // The first chunk is being written and ten are held: the eleventh read
                    // fills the limit and waits, so a twelfth means the limit didn't hold.
                    if (source.reads() == 11 && !released.load())
                        readPastTheLimit.store(true);
                    return source.read(b, n);
                },
                [&](const QByteArray &chunk) {
                    std::unique_lock lock(mutex);
                    release.wait(lock, [&] { return released.load(); });
                    written += chunk;
                },
                kLimit);
    });
    const QDeadlineTimer deadline(10000);
    while (source.reads() < 11 && !deadline.hasExpired())
        std::this_thread::yield();
    EXPECT_EQ(source.reads(), 11) << "the reading waited for the write before the limit";
    {
        const std::scoped_lock lock(mutex);
        released.store(true);
    }
    release.notify_all();
    running.join();
    EXPECT_FALSE(readPastTheLimit.load());
    EXPECT_EQ(written, source.expected());
}

TEST(Relay, AReadLargerThanTheLimitIsStillWritten)
{
    Source source(3, 4096);
    QByteArray written;
    relay([&source](char *b, qint64 n) { return source.read(b, n); },
          [&written](const QByteArray &chunk) { written += chunk; }, 100);
    EXPECT_EQ(written, source.expected());
}

TEST(Relay, AnErrorEndsTheInputAfterWhatCameBefore)
{
    int reads = 0;
    QByteArray written;
    relay(
            [&reads](char *b, qint64) -> qint64 {
                if (++reads > 2)
                    return -1;
                b[0] = 'x';
                return 1;
            },
            [&written](const QByteArray &chunk) { written += chunk; });
    EXPECT_EQ(written, QByteArray("xx"));
}
