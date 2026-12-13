#pragma once

/// @file log.h
/// @brief A log for code that isn't Qt (design 0102): Sonde::log() puts a line into Sonde's
///        "log" events, as qWarning() does in a Qt application. No Qt types, so code that
///        doesn't use Qt can call it.

#include <sonde/sonde_core_export.h>

#include <string_view>

namespace Sonde {

/// @brief Log severity, matching MCP's levels (RFC 5424 syslog), lowest first.
enum class LogLevel {
    Debug, ///< Detailed debugging information.
    Info, ///< General informational messages.
    Notice, ///< Normal but significant events.
    Warning, ///< Warning conditions.
    Error, ///< Error conditions.
    Critical, ///< Critical conditions.
    Alert, ///< Action must be taken immediately.
    Emergency, ///< The system is unusable.
};

/// @brief Logs @p message, of @p category (may be empty), at @p level, into Sonde's "log"
///        events, which event_read and event_wait read.
///
/// From any thread, at any time: lines logged before Sonde's server runs are kept. It takes
/// a short lock and copies the strings, so it isn't for a real-time thread (use
/// Sonde::mark() there). At most 1000 lines wait to be read into Sonde's events; past that,
/// lines are dropped, and the next one that gets through says how many went. It doesn't
/// print anything: the application's own log stays as it is.
SONDE_CORE_EXPORT void log(LogLevel level, std::string_view category, std::string_view message);

} // namespace Sonde
