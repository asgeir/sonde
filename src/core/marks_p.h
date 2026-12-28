#pragma once

/// @file marks_p.h
/// @brief Private: reading timing marks (design 0068), and naming the calling thread's.

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace Sonde {
class Server;
} // namespace Sonde

namespace Sonde::Detail {

/// @brief One mark, as read.
struct MarkRecord
{
    std::uint64_t number = 0; ///< Its place among the process's marks, from 0.
    std::int64_t ns = 0; ///< steady_clock, in nanoseconds.
    std::string name; ///< Its name.
    std::string id; ///< Its correlation id.
    std::string thread; ///< The thread that took it.
    bool cut = false; ///< Whether its name or id was cut to fit.
};

/// @brief What readMarks() found.
struct MarkBatch
{
    std::vector<MarkRecord> marks; ///< Marks numbered from the cursor up to complete, in order.
    /// @brief Every mark numbered below this has been taken: it is either in marks, or lost
    ///        (overwritten in its thread's ring before it was read).
    std::uint64_t complete = 0;
    /// @brief The number of the process's last mark when they were read: below the cursor,
    ///        the cursor came from another run of the process.
    std::uint64_t last = 0;
};

/// @brief The marks numbered from @p from on that are complete now. Waits a moment for
///        marks being written; never makes a writer wait.
MarkBatch readMarks(std::uint64_t from);

/// @brief How many marks a thread's ring keeps: setMarkCapacity()'s, else
///        SONDE_MARK_CAPACITY's once a thread has marked, else 8192 (design 0166).
std::size_t markCapacity();

/// @brief The capacity SONDE_MARK_CAPACITY's @p value asks for: a whole number of 64 or
///        more; none for anything else, or for null or "" (design 0166).
std::optional<std::size_t> markCapacityFrom(const char *value);

/// @brief Names the calling thread in marks, as a ThreadPort does.
void setMarkThreadName(const std::string &name);
/// @brief The calling thread's name, without Qt: the one setMarkThreadName() gave it, else
///        the system's, else "" (for Sonde::log(), design 0102).
std::string callingThreadName();

/// @brief Which clock the marks are on, so that another process can tell whether its marks
///        can be compared: "linux boot=<boot id> timens=<ns>", "macos boot=<s>" or
///        "windows boot=<s>".
std::string markClock();

/// @brief Calls @p callback once the process has taken a mark: now, on this thread, if it
///        has; else on the thread of the first mark, which it must not keep waiting.
void whenMarked(std::function<void()> callback);

/// @brief Registers mark_read on @p server once the process has taken a mark, so that an
///        application without marks doesn't pay for it in its tool list.
void installMarkRead(Server &server);

} // namespace Sonde::Detail
