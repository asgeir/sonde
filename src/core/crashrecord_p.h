#pragma once

/// @file crashrecord_p.h
/// @brief Private: the record a fatal signal leaves beside the local socket (design 0139).

#include <sonde/sonde_core_export.h>

#include <QtCore/QString>

namespace Sonde::Detail::CrashRecord {

/// @brief From the event loop's next turn, records a fatal signal (SIGSEGV, SIGBUS, SIGILL,
///        SIGFPE, SIGABRT) in `NAME.crash` beside the local socket at @p socketPath, then
///        hands the signal to the handler that was there before (design 0139). For one
///        socket at a time, the first, until uninstall(); not on Windows, nor with
///        SONDE_CRASH_RECORD=0.
SONDE_CORE_EXPORT void install(const QString &socketPath);

/// @brief Puts back the handlers install() replaced: Sonde's server is going.
SONDE_CORE_EXPORT void uninstall();

/// @brief Removes the crash record of an earlier copy beside @p socketPath: this one
///        listens there now.
SONDE_CORE_EXPORT void forget(const QString &socketPath);

} // namespace Sonde::Detail::CrashRecord
