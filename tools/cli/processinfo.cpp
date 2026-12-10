/// @file processinfo.cpp
/// @brief Whether a pid is still the process `sonde` started: when it started, and whether
///        it is alive (design 0030).

#include "processes.h"

#include <QtCore/QDateTime>
#include <QtCore/QLocale>

#if defined(Q_OS_WIN)
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
#else
#  include <csignal>
#  include <sys/types.h>
#  if defined(Q_OS_LINUX)
#    include <QtCore/QFile>
#    include <unistd.h>
#  elif defined(Q_OS_MACOS)
#    include <sys/proc.h>
#    include <sys/sysctl.h>

#    include <array>
#  else
#    include <QtCore/QProcess>
#  endif
#endif

#include <optional>

namespace Sonde::Cli {

namespace {

#ifndef Q_OS_WIN

/// @brief @p secs since the epoch as `ps -o lstart=` shows it: local time, in the C locale,
///        "Tue Dec  1 13:04:05 2026".
[[maybe_unused]] QString lstart(qint64 secs)
{
    const QDateTime t = QDateTime::fromSecsSinceEpoch(secs);
    const QLocale c = QLocale::c();
    return QStringLiteral("%1 %2 %3")
            .arg(c.toString(t, QStringLiteral("ddd MMM")),
                 QStringLiteral("%1").arg(t.date().day(), 2, 10, QLatin1Char(' ')),
                 c.toString(t, QStringLiteral("HH:mm:ss yyyy")));
}

#endif

/// @brief What `sonde` knows of a process: when it started, and whether it is a zombie.
struct ProcessInfo
{
    QString started; ///< When it started, as processStartTime() gives it.
    QString earlier; ///< As sonde before 1.15 recorded it, where that differs (POSIX: lstart).
    bool zombie = false; ///< Whether it has exited, and not been reaped yet.
};

#if defined(Q_OS_WIN)

/// @brief Process @p pid's creation time and whether it has ended, or nothing if it can't be
///        opened.
std::optional<ProcessInfo> info(qint64 pid)
{
    // SYNCHRONIZE, to see when it has ended: TerminateProcess() (taskkill /F) sets the exit
    // code at once, but closes the process's handles, its named pipes among them, after;
    // only the process object being signalled says they are closed.
    bool canWait = true;
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE,
                                 static_cast<DWORD>(pid));
    if (process == nullptr) {
        canWait = false;
        process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, static_cast<DWORD>(pid));
    }
    if (process == nullptr)
        return std::nullopt;
    FILETIME created{ };
    FILETIME exited{ };
    FILETIME kernel{ };
    FILETIME user{ };
    ProcessInfo out;
    if (GetProcessTimes(process, &created, &exited, &kernel, &user)) {
        out.started =
                QString::number((quint64{ created.dwHighDateTime } << 32U) | created.dwLowDateTime);
    }
    if (canWait) {
        out.zombie = WaitForSingleObject(process, 0) == WAIT_OBJECT_0;
    } else {
        DWORD code = 0;
        out.zombie = !GetExitCodeProcess(process, &code) || code != STILL_ACTIVE;
    }
    CloseHandle(process);
    return out;
}

#elif defined(Q_OS_LINUX)

/// @brief This boot's id, which another boot doesn't share.
QString bootId()
{
    QFile f(QStringLiteral("/proc/sys/kernel/random/boot_id"));
    if (!f.open(QIODevice::ReadOnly))
        return { };
    return QString::fromLatin1(f.readAll().trimmed());
}

/// @brief The boot time, in seconds since the epoch, from /proc/stat. The kernel computes it
///        from the wall clock, so a step of the clock moves it: only for the form before 1.15.
qint64 bootTime()
{
    QFile f(QStringLiteral("/proc/stat"));
    if (!f.open(QIODevice::ReadOnly))
        return 0;
    for (const QByteArray &line : f.readAll().split('\n')) {
        if (line.startsWith("btime "))
            return line.mid(6).trimmed().toLongLong();
    }
    return 0;
}

/// @brief Process @p pid's state and start, from /proc/<pid>/stat, as ps reads them.
std::optional<ProcessInfo> info(qint64 pid)
{
    QFile f(QStringLiteral("/proc/%1/stat").arg(pid));
    if (!f.open(QIODevice::ReadOnly))
        return std::nullopt;
    const QByteArray text = f.readAll();
    // After the command's name, which may hold spaces and parentheses: the state, then from
    // the fourth field on; the number of threads is the 20th, the start time (in clock ticks
    // after boot) the 22nd.
    const QList<QByteArray> fields = text.mid(text.lastIndexOf(')') + 2).split(' ');
    constexpr qsizetype kThreads = 20 - 3;
    constexpr qsizetype kStartTime = 22 - 3;
    if (fields.size() <= kStartTime)
        return std::nullopt;
    const long hz = sysconf(_SC_CLK_TCK);
    ProcessInfo out;
    // The main thread shows Z as soon as it has exited, while the process's other threads
    // (Sonde's "sonde-io" worker, say) may still be ending, with its files and sockets still
    // open. Only when they are gone too has the process let go of its endpoints.
    out.zombie =
            (fields.at(0) == "Z" || fields.at(0) == "X") && fields.at(kThreads).toLongLong() <= 1;
    // Clock ticks after boot: the wall clock doesn't enter into it.
    out.started = bootId() + u' ' + QString::fromLatin1(fields.at(kStartTime));
    if (hz > 0)
        out.earlier = lstart(bootTime() + fields.at(kStartTime).toLongLong() / hz);
    return out;
}

#elif defined(Q_OS_MACOS)

/// @brief Process @p pid's state and start, from sysctl(KERN_PROC), as ps reads them. Not
///        proc_pidinfo(): that fails while a process exits, which can take long enough for a
///        multi-threaded application that it still holds its sockets (design 0030).
std::optional<ProcessInfo> info(qint64 pid)
{
    std::array<int, 4> mib{ CTL_KERN, KERN_PROC, KERN_PROC_PID, static_cast<int>(pid) };
    kinfo_proc process{ };
    size_t size = sizeof(process);
    if (sysctl(mib.data(), static_cast<u_int>(mib.size()), &process, &size, nullptr, 0) != 0
        || size == 0) {
        return std::nullopt;
    }
    const timeval &start = process.kp_proc.p_starttime;
    return ProcessInfo{
        QStringLiteral("%1.%2").arg(start.tv_sec).arg(start.tv_usec, 6, 10, QLatin1Char('0')),
        lstart(static_cast<qint64>(start.tv_sec)), process.kp_proc.p_stat == SZOMB
    };
}

#else

/// @brief Process @p pid's state and start, from ps, as the Python `sonde` read them.
std::optional<ProcessInfo> info(qint64 pid)
{
    const auto ps = [pid](const QString &field, bool utc) {
        QProcess p;
        if (utc) {
            QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
            env.insert(QStringLiteral("TZ"), QStringLiteral("UTC0"));
            env.insert(QStringLiteral("LC_ALL"), QStringLiteral("C"));
            p.setProcessEnvironment(env);
        }
        p.start(QStringLiteral("ps"),
                { QStringLiteral("-o"), field, QStringLiteral("-p"), QString::number(pid) });
        p.waitForFinished(-1);
        return QString::fromLocal8Bit(p.readAllStandardOutput()).trimmed();
    };
    const QString state = ps(QStringLiteral("stat="), false);
    if (state.isEmpty())
        return std::nullopt;
    return ProcessInfo{ ps(QStringLiteral("lstart="), true), ps(QStringLiteral("lstart="), false),
                        state.startsWith(u'Z') };
}

#endif

} // namespace

QString processStartTime(qint64 pid)
{
    const auto found = info(pid);
    return found ? found->started : QString();
}

bool processStartedAt(qint64 pid, const QString &recorded)
{
    if (recorded.isEmpty())
        return false;
    const auto found = info(pid);
    return found
            && ((!found->started.isEmpty() && found->started == recorded)
                || (!found->earlier.isEmpty() && found->earlier == recorded));
}

bool processAlive(qint64 pid)
{
    if (pid <= 0)
        return false;
#ifndef Q_OS_WIN
    // Not there, or another user's process: either way not ours.
    if (::kill(static_cast<pid_t>(pid), 0) != 0)
        return false;
    // It exists: gone only once it is a zombie, which has closed its files and sockets. If
    // its state can't be read (it may be exiting), it isn't gone yet.
    const auto found = info(pid);
    return !found || !found->zombie;
#else
    const auto found = info(pid);
    return found && !found->zombie;
#endif
}

} // namespace Sonde::Cli
