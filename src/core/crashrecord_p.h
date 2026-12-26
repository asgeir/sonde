#pragma once

/// @file crashrecord_p.h
/// @brief Private: the record a fatal signal leaves beside the local socket (design 0139).

#include <sonde/sonde_core_export.h>

#include <QtCore/QString>

namespace Sonde::Detail::CrashRecord {

/// @brief From now on, records a fatal signal (SIGSEGV, SIGBUS, SIGILL,
///        SIGFPE, SIGABRT) in `NAME.crash` beside the local socket at @p socketPath, then
///        lets happen what would have without Sonde: the handlers that were there before, or
///        the default action (design 0139). Again on the event loop's next turn, over the
///        handlers that the application installs as it starts (design 0155). Beside one socket, the first of those listened
///        on; when that one goes, beside another. On macOS, not for a signal that the
///        application handles itself already. Not on Windows, nor with
///        SONDE_CRASH_RECORD=0. Any thread.
SONDE_CORE_EXPORT void install(const QString &socketPath);

/// @brief The server no longer listens at @p socketPath: a crash is recorded beside another
///        socket, or, with none left, the handlers install() replaced are put back.
SONDE_CORE_EXPORT void uninstall(const QString &socketPath);

/// @brief Removes the crash record of an earlier copy beside @p socketPath: this one
///        listens there now.
SONDE_CORE_EXPORT void forget(const QString &socketPath);

} // namespace Sonde::Detail::CrashRecord
