#pragma once

/// @file freeze_p.h
/// @brief Private: a thread blocked on purpose by app_freeze (design 0063), and the mark it
///        leaves for the stalls source and app_status.

#include <QtCore/QString>

#include <chrono>
#include <cstdint>

namespace Sonde::Detail {

/// @brief What a stall caused by app_freeze says it was caused by: its data's "cause", and the
///        start of its message.
inline QString freezeCause()
{
    return QStringLiteral("app_freeze");
}

/// @brief Blocks the calling thread for @p duration, by waiting, not by using a CPU. On the main
///        thread, marks it as frozen meanwhile.
void freezeFor(std::chrono::milliseconds duration);
/// @brief Whether app_freeze is blocking the main thread now. Any thread.
bool mainThreadFrozen();
/// @brief How many times app_freeze has started to block the main thread. Any thread.
std::uint64_t mainThreadFreezes();

} // namespace Sonde::Detail
