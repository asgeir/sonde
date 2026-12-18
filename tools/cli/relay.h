#pragma once

/// @file relay.h
/// @brief The relay between the application's output and `.sonde/state/app.log` (design
///        0128): the application writes to a pipe, never to the file, so a slow disk never
///        makes it wait.

#include <QtCore/QByteArray>
#include <QtCore/QString>

#include <functional>

namespace Sonde::Cli {

/// @brief How much the relay holds unwritten before it stops reading: 16 MiB (design 0128,
///        D3).
inline constexpr qsizetype kRelayLimit = qsizetype{ 16 } * 1024 * 1024;

/// @brief Copies what @p read gives to @p write, in order, until @p read returns 0 or less,
///        and returns once all of it is written. @p read runs on a thread of its own and
///        @p write on the caller's, so a @p write that waits on a slow disk doesn't stop the
///        reading: up to @p limit bytes are held between them, and only past that does the
///        reading wait. Each read is written as it comes, not batched (D4).
/// @param read Reads into the buffer it is given, up to the size given; returns how many
///        bytes it read, 0 at the end, less than 0 on an error, which ends the input too.
/// @param write Writes one read's bytes. Its errors are its own: the relay goes on.
void relay(const std::function<qint64(char *, qint64)> &read,
           const std::function<void(const QByteArray &)> &write, qsizetype limit = kRelayLimit);

/// @brief `sonde __relay FILE`, hidden: what `sonde start` runs beside the application.
///        Appends its standard input to @p file until the end of it. It ignores the signals
///        that would stop it by accident (SIGTERM, SIGINT, SIGHUP), and Ctrl+C on Windows:
///        once it is gone, the application's next write to its output would end it with
///        SIGPIPE (0128, "What if the relay dies?").
/// @return The exit status: 0.
int relayCommand(const QString &file);

} // namespace Sonde::Cli
