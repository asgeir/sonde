#pragma once

/// @file log_p.h
/// @brief Private: the lines Sonde::log() keeps, for the log event source (design 0102).

#include <sonde/log.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace Sonde::Detail {

/// @brief One line from Sonde::log().
struct LogLine
{
    LogLevel level = LogLevel::Info; ///< Its level.
    std::string category; ///< Its category; may be empty.
    std::string message; ///< What it says.
    std::string thread; ///< The thread that logged it, if it has a name.
    std::int64_t msSinceEpoch = 0; ///< When, on the system clock.
    std::size_t droppedBefore = 0; ///< Lines dropped just before it, the queue being full.
};

/// @brief The lines waiting, oldest first, taken out of the queue. Any thread.
std::vector<LogLine> takeLogLines();

/// @brief Sets what Sonde::log() calls, once per batch of lines, to have them read; empty
///        for none. It is called outside the queue's lock, from the thread that logs, and
///        may take the lines there. A copy may still be called after this returns, so it
///        must keep nothing that can go: find the reader under the reader's own lock.
void setLogWake(std::function<void()> wake);

/// @brief Records now the log lines the active LogEventSource queued on its own thread (a
///        qDebug() there, or Sonde::log()), so a reply sent next comes after them (design
///        0110). Does nothing on another thread, whose lines are recorded as they come.
///        Defined in logeventsource.cpp.
void deliverQueuedLogLines();

} // namespace Sonde::Detail
