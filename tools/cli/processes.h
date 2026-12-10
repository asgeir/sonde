#pragma once

/// @file processes.h
/// @brief What `sonde` needs from the platform to run the application (design 0030): start
///        it in a process group of its own, know whether a pid is still the process it
///        started, and stop it with what it started.

#include <QtCore/QProcess>
#include <QtCore/QString>

#include <array>

namespace Sonde::Cli {

/// @brief Prepares @p process to start the application in a group of its own (a new session
///        on POSIX, a new process group on Windows), so that it keeps running after `sonde`
///        exits and can be stopped with what it starts.
void startInOwnGroup(QProcess &process);

/// @brief Makes `sonde`'s own standard input, output and error not inherited by the
///        processes it starts, for as long as it exists: on Windows, QProcess lets a child
///        inherit every inheritable handle, and a child that outlives the command (the
///        application, or a build server) would keep a caller's pipe open. Nothing on POSIX,
///        where the child's 0, 1 and 2 are replaced.
class StdHandlesNotInherited
{
public:
    /// @brief Makes the handles not inherited, remembering how they were.
    StdHandlesNotInherited();
#ifdef Q_OS_WIN
    /// @brief Puts them back.
    ~StdHandlesNotInherited();
#else
    /// @brief Nothing to put back.
    ~StdHandlesNotInherited() = default;
#endif
    Q_DISABLE_COPY_MOVE(StdHandlesNotInherited)

private:
    [[maybe_unused]] std::array<unsigned long, 3>
            m_flags{ }; ///< Each handle's flags before (Windows).
};

/// @brief When process @p pid started, or an empty string if it is unknown. In a form that
///        neither the time zone nor a step of the clock changes: on Linux the boot's id and the
///        start in clock ticks after boot, on macOS the kernel's start time in seconds and
///        microseconds, on Windows the creation time (a FILETIME, in decimal), elsewhere what
///        `ps -o lstart=` gives in UTC.
QString processStartTime(qint64 pid);

/// @brief Whether process @p pid started when @p recorded says: processStartTime() as it was
///        then, or, from a pid file written before 1.15, the start as `ps -o lstart=` gave it
///        in local time ("Tue Dec  1 13:04:05 2026").
bool processStartedAt(qint64 pid, const QString &recorded);

/// @brief Whether process @p pid exists and is ours to signal: not gone, not another user's,
///        and not a zombie. A process that is exiting is alive until it is a zombie with no
///        thread left but its main one (on Linux the main thread is a zombie as soon as it
///        has exited, while the others end): until then it may still hold its sockets.
bool processAlive(qint64 pid);

/// @brief Stops the application's process group (POSIX: SIGTERM, or SIGKILL if @p kill), or
///        ends its process tree (Windows, at once in either case).
/// @return Whether there was something to signal.
bool signalGroup(qint64 pid, bool kill);

} // namespace Sonde::Cli
