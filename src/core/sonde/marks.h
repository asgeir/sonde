#pragma once

/// @file marks.h
/// @brief Timing marks (design 0068): a named point in time with a correlation id, taken
///        from any thread without waiting. No Qt types, so code that doesn't use Qt can
///        call it. mark_read reads them; `sonde marks` matches them across processes.

#include <sonde/sonde_core_export.h>

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace Sonde {

#ifndef SONDE_NO_MARKS

/// @brief Records that @p name happened now, for @p id: the time (std::chrono::steady_clock,
///        in nanoseconds), the name, the id and the thread.
///
/// Takes a few tens of nanoseconds, and never waits or allocates, except at a thread's first
/// mark: that one makes the thread's ring, and may wait a moment for a lock that reading the
/// marks takes too. A name longer than 32 bytes, or an id longer than 40, is cut, and the
/// mark says so. Each thread keeps its latest marks in a ring of its own
/// (setMarkCapacity()); the oldest go when it is full. A mark taken as the thread ends,
/// after its ring was given back, is dropped.
SONDE_CORE_EXPORT void mark(std::string_view name, std::string_view id) noexcept;

/// @brief Records that @p name happened now, for the numeric @p id.
SONDE_CORE_EXPORT void mark(std::string_view name, std::uint64_t id) noexcept;

/// @brief Sets how many marks each thread keeps: 8192 by default, at least 64. Applies to
///        threads that take their first mark after the call.
SONDE_CORE_EXPORT void setMarkCapacity(std::size_t marksPerThread);

#else

// SONDE_NO_MARKS: marks compile to nothing.
inline void mark(std::string_view, std::string_view) noexcept { }
inline void mark(std::string_view, std::uint64_t) noexcept { }
inline void setMarkCapacity(std::size_t) { }

#endif

} // namespace Sonde
