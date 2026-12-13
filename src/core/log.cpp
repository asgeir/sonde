/// @file log.cpp
/// @brief Sonde::log(): lines from code that isn't Qt, kept until the log event source reads
///        them (design 0102).

#include <sonde/log.h>

#include "log_p.h"
#include "marks_p.h"

#include <chrono>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <utility>

namespace Sonde {

namespace Detail {

namespace {

/// @brief Most lines kept for the log event source to read.
constexpr std::size_t kMaxLogLines = 1000;

/// @brief The lines waiting, and how the reader is woken.
struct LogQueue
{
    std::mutex mutex; ///< Guards what follows.
    std::deque<LogLine> lines; ///< Waiting to be read.
    std::size_t dropped = 0; ///< Lines dropped since the last that got through.
    std::function<void()> wake; ///< Wakes the reader; empty while there is none.
    bool wakePending = false; ///< wake was called, and the reader hasn't taken the lines yet.
};

/// @brief The process's queue. Never destroyed: a thread may log during exit.
LogQueue &queue()
{
    static auto *q = new LogQueue;
    return *q;
}

} // namespace

std::vector<LogLine> takeLogLines()
{
    LogQueue &q = queue();
    const std::scoped_lock lock(q.mutex);
    q.wakePending = false;
    std::vector<LogLine> out(std::make_move_iterator(q.lines.begin()),
                             std::make_move_iterator(q.lines.end()));
    q.lines.clear();
    return out;
}

void setLogWake(std::function<void()> wake)
{
    std::function<void()> previous; // destroyed outside the lock
    LogQueue &q = queue();
    const std::scoped_lock lock(q.mutex);
    previous = std::exchange(q.wake, std::move(wake));
    q.wakePending = false;
}

} // namespace Detail

void log(LogLevel level, std::string_view category, std::string_view message)
{
    Detail::LogLine line;
    line.level = level;
    line.category = std::string(category);
    line.message = std::string(message);
    line.thread = Detail::callingThreadName();
    line.msSinceEpoch = std::chrono::duration_cast<std::chrono::milliseconds>(
                                std::chrono::system_clock::now().time_since_epoch())
                                .count();
    Detail::LogQueue &q = Detail::queue();
    std::function<void()> wake;
    {
        const std::scoped_lock lock(q.mutex);
        if (q.lines.size() >= Detail::kMaxLogLines) {
            ++q.dropped;
            return;
        }
        line.droppedBefore = std::exchange(q.dropped, 0);
        q.lines.push_back(std::move(line));
        if (q.wake && !q.wakePending) { // once per batch
            q.wakePending = true;
            wake = q.wake;
        }
    }
    // Outside the lock: the reader may take the lines on this very thread. The wake keeps
    // nothing that can go; it finds the reader under the reader's own lock.
    if (wake)
        wake();
}

} // namespace Sonde
