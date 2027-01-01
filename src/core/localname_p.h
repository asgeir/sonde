#pragma once

/// @file localname_p.h
/// @brief Private: who holds a local server name, and the record a copy that couldn't listen
///        on it leaves beside the socket (design 0105).
///
/// Header-only, and QtCore only, because two programs include it: Sonde::Core, which writes
/// the record, and the bridge, which reads it and runs in containers without Sonde::Core.
/// Best effort throughout: what can't be learnt is -1, empty or nothing.

#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QList>
#include <QtCore/QString>

#include <array>
#include <cstdio>
#include <cstring>
#include <optional>

#if defined(Q_OS_WIN)
#  include <qt_windows.h>
#else
#  include <sys/socket.h>
#  include <cerrno>
#  include <csignal>
#  include <unistd.h>
#  include <sys/un.h>
#  include <sys/stat.h>
#  include <fcntl.h>
#  if defined(Q_OS_MACOS)
#    include <libproc.h>
#    include <sys/proc.h>
#    include <sys/sysctl.h>
#  endif
#endif

namespace Sonde::LocalName {

/// @brief The program process @p pid runs, as a full path, or empty.
inline QString executableOf(qint64 pid)
{
    if (pid <= 0)
        return { };
#if defined(Q_OS_LINUX)
    return QFile::symLinkTarget(QStringLiteral("/proc/%1/exe").arg(pid));
#elif defined(Q_OS_MACOS)
    std::array<char, PROC_PIDPATHINFO_MAXSIZE> path{ };
    const int length =
            proc_pidpath(static_cast<int>(pid), path.data(), static_cast<uint32_t>(path.size()));
    return length > 0 ? QString::fromUtf8(path.data(), length) : QString();
#elif defined(Q_OS_WIN)
    const HANDLE process =
            OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, static_cast<DWORD>(pid));
    if (!process)
        return { };
    std::array<wchar_t, 32768> path{ };
    auto size = static_cast<DWORD>(path.size());
    const bool ok = QueryFullProcessImageNameW(process, 0, path.data(), &size);
    CloseHandle(process);
    return ok ? QString::fromWCharArray(path.data(), static_cast<qsizetype>(size)) : QString();
#else
    return { };
#endif
}

/// @brief The process that listens at the other end of @p descriptor, a connected
///        QLocalSocket's socketDescriptor(), or -1.
inline qint64 listenerOf(qintptr descriptor)
{
#if defined(Q_OS_LINUX)
    // On the connecting side, SO_PEERCRED gives the listener's credentials.
    ucred credentials{ };
    socklen_t size = sizeof(credentials);
    if (getsockopt(static_cast<int>(descriptor), SOL_SOCKET, SO_PEERCRED, &credentials, &size) != 0
        || credentials.pid <= 0) {
        return -1;
    }
    return credentials.pid;
#elif defined(Q_OS_MACOS)
    pid_t pid = 0;
    socklen_t size = sizeof(pid);
    if (getsockopt(static_cast<int>(descriptor), SOL_LOCAL, LOCAL_PEERPID, &pid, &size) != 0
        || pid <= 0) {
        return -1;
    }
    return pid;
#elif defined(Q_OS_WIN)
    ULONG pid = 0;
    // NOLINTNEXTLINE(performance-no-int-to-ptr): QLocalSocket's descriptor is the pipe's HANDLE
    if (!GetNamedPipeServerProcessId(reinterpret_cast<HANDLE>(descriptor), &pid) || pid == 0)
        return -1;
    return pid;
#else
    Q_UNUSED(descriptor);
    return -1;
#endif
}

/// @brief Whether process @p pid has ended and waits only for its parent to ask how: nothing of
///        it is left but its number.
inline bool isZombie(qint64 pid)
{
#if defined(Q_OS_LINUX)
    QFile stat(QStringLiteral("/proc/%1/stat").arg(pid));
    if (!stat.open(QIODevice::ReadOnly))
        return false;
    // "123 (name) Z ...": the name may have anything in it, also a parenthesis.
    const QByteArray line = stat.read(1024);
    const qsizetype name = line.lastIndexOf(')');
    return name >= 0 && line.mid(name + 2, 1) == "Z";
#elif defined(Q_OS_MACOS)
    std::array<int, 4> which{ CTL_KERN, KERN_PROC, KERN_PROC_PID, static_cast<int>(pid) };
    kinfo_proc facts = { };
    std::size_t size = sizeof(facts);
    return sysctl(which.data(), static_cast<unsigned>(which.size()), &facts, &size, nullptr, 0) == 0
            && size == sizeof(facts) && facts.kp_proc.p_stat == SZOMB;
#else
    Q_UNUSED(pid);
    return false;
#endif
}

/// @brief Whether process @p pid runs (one of another user's counts; one that ended and that its
///        parent hasn't asked about doesn't).
inline bool isAlive(qint64 pid)
{
    if (pid <= 0)
        return false;
#if defined(Q_OS_WIN)
    const HANDLE process = OpenProcess(SYNCHRONIZE, FALSE, static_cast<DWORD>(pid));
    if (!process)
        return GetLastError() == ERROR_ACCESS_DENIED;
    const bool running = WaitForSingleObject(process, 0) == WAIT_TIMEOUT;
    CloseHandle(process);
    return running;
#else
    return (kill(static_cast<pid_t>(pid), 0) == 0 || errno == EPERM) && !isZombie(pid);
#endif
}

/// @brief "pid 1127 (/build/bin/dolphin)", or "pid 1127" if its program can't be learnt.
inline QString describe(qint64 pid)
{
    const QString program = executableOf(pid);
    return program.isEmpty() ? QStringLiteral("pid %1").arg(pid)
                             : QStringLiteral("pid %1 (%2)").arg(pid).arg(program);
}

#if !defined(Q_OS_WIN)
/// @brief The most bytes a local socket's path can have: its address ends with a 0 byte.
inline constexpr qsizetype kMaxPath = sizeof(sockaddr_un::sun_path) - 1;

/// @brief The path of the local socket named @p name: a name that isn't a path goes in the
///        temporary directory, as Qt puts it.
inline QString socketPath(const QString &name)
{
    return QDir::isAbsolutePath(name) ? name : QDir::tempPath() + u'/' + name;
}
#endif

/// @brief Why no local socket can have the name @p name, or empty: on Unix, a path
///        longer than a socket's address holds, which Qt reports only as a name it can't
///        find ("Invalid name") or a "Name error". A name that isn't a path goes in the
///        temporary directory, as Qt puts it; another process's may be another.
inline QString nameProblem(const QString &name)
{
#if defined(Q_OS_WIN)
    Q_UNUSED(name);
    return { };
#else
    const QString path = socketPath(name);
    const qsizetype length = QFile::encodeName(path).size();
    if (length <= kMaxPath)
        return { };
    return QStringLiteral("its path, %1, is %2 bytes, longer than the %3 a local socket's "
                          "path can have; give a shorter name, or an absolute path")
            .arg(path)
            .arg(length)
            .arg(kMaxPath);
#endif
}

/// @brief Where the record of a refusal to listen on @p name is: beside the socket, which
///        is where Qt puts it (a name that isn't a path goes in the temporary directory); on
///        Windows, where a pipe has no directory, in the temporary directory.
inline QString recordPath(const QString &name)
{
#if defined(Q_OS_WIN)
    QString safe = name.section(u'\\', -1);
    for (QChar &c : safe) {
        if (!c.isLetterOrNumber() && c != u'-' && c != u'_' && c != u'.')
            c = u'_';
    }
    return QDir::tempPath() + QStringLiteral("/sonde-") + safe + QStringLiteral(".refused");
#else
    const QString socket = QDir::isAbsolutePath(name) ? name : QDir::tempPath() + u'/' + name;
    return socket + QStringLiteral(".refused");
#endif
}

/// @brief A copy that couldn't listen on a name because another process held it.
struct Refusal
{
    qint64 pid = -1; ///< The copy that couldn't listen.
    qint64 holder = -1; ///< The process that held the name, if the copy could learn it.
    QDateTime at; ///< When.
};

/// @brief Writes @p record to @p path: to a file of its own first, made new (O_EXCL, which
///        no link satisfies), then renamed over @p path, which replaces a link planted there
///        rather than writing through it, as QSaveFile would. @p pid makes the first file's
///        name this process's. Best effort.
inline void writeRecord(const QString &path, qint64 pid, const QJsonObject &record)
{
    const QString part = path + QStringLiteral(".%1.part").arg(pid);
    QFile file(part);
    if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly))
        return;
    file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    const bool written = file.write(QJsonDocument(record).toJson(QJsonDocument::Compact)) > 0;
    file.close();
#if defined(Q_OS_WIN)
    const bool renamed =
            written
            && MoveFileExW(
                    reinterpret_cast<const wchar_t *>(QDir::toNativeSeparators(part).utf16()),
                    reinterpret_cast<const wchar_t *>(QDir::toNativeSeparators(path).utf16()),
                    MOVEFILE_REPLACE_EXISTING);
#else
    const bool renamed = written
            && std::rename(QFile::encodeName(part).constData(), QFile::encodeName(path).constData())
                    == 0;
#endif
    if (!renamed)
        QFile::remove(part);
}

/// @brief Records that process @p pid couldn't listen on @p name, which @p holder holds (-1
///        if unknown). Only numbers go in the file: a reader shows nothing it says as text.
///        One another user owns in a sticky directory such as /tmp can't be replaced, and
///        stays.
inline void writeRefusal(const QString &name, qint64 pid, qint64 holder)
{
    writeRecord(
            recordPath(name), pid,
            QJsonObject{
                    { QStringLiteral("pid"), pid },
                    { QStringLiteral("holder"), holder },
                    { QStringLiteral("at"), QDateTime::currentDateTimeUtc().toString(Qt::ISODate) },
            });
}

/// @brief Whether the current user owns the file at @p path, and it isn't a link.
inline bool ownedHere(const QString &path)
{
    const QFileInfo info(path);
    if (!info.exists() || info.isSymLink())
        return false;
#if defined(Q_OS_WIN)
    return true; // the temporary directory is the user's own
#else
    return info.ownerId() == static_cast<uint>(geteuid());
#endif
}

/// @brief Forgets a refusal to listen on @p name: a copy now listens on it.
inline void clearRefusal(const QString &name)
{
    const QString path = recordPath(name);
    if (ownedHere(path))
        QFile::remove(path);
}

/// @brief Where the record that Sonde listens on the local socket at @p socketPath is
///        (design 0136): beside it. Empty on Windows, where a pipe has no directory.
inline QString markerPath(const QString &socketPath)
{
#if defined(Q_OS_WIN)
    Q_UNUSED(socketPath);
    return { };
#else
    return socketPath + QStringLiteral(".sonde");
#endif
}

/// @brief Records that process @p pid, a Sonde server, listens on the local socket at
///        @p socketPath, so that `sonde` can tell it from other programs' (design 0136).
inline void writeMarker(const QString &socketPath, qint64 pid)
{
    if (const QString path = markerPath(socketPath); !path.isEmpty())
        writeRecord(path, pid, QJsonObject{ { QStringLiteral("pid"), pid } });
}

/// @brief Removes the record of process @p pid's socket at @p socketPath, if it is still
///        that process's: another copy may have taken the name since.
inline void clearMarker(const QString &socketPath, qint64 pid)
{
    const QString path = markerPath(socketPath);
    if (path.isEmpty() || !ownedHere(path))
        return;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return;
    const qint64 recorded = QJsonDocument::fromJson(file.read(256))
                                    .object()
                                    .value(QStringLiteral("pid"))
                                    .toInteger(-1);
    file.close();
    if (recorded == pid)
        QFile::remove(path);
}

/// @brief The process id in the record beside the socket at @p socketPath, if this user
///        wrote one; else -1.
inline qint64 markedPid(const QString &socketPath)
{
    const QString path = markerPath(socketPath);
    if (path.isEmpty() || !ownedHere(path))
        return -1;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return -1;
    return QJsonDocument::fromJson(file.read(256))
            .object()
            .value(QStringLiteral("pid"))
            .toInteger(-1);
}

/// @brief Removes the records of process @p pid's sockets in the temporary directory:
///        `sonde stop` ended it, and it didn't crash (design 0139).
inline void clearMarkersOf(qint64 pid)
{
#if !defined(Q_OS_WIN)
    const QDir dir(QDir::tempPath());
    const QStringList markers =
            dir.entryList({ QStringLiteral("*.sonde") }, QDir::Files | QDir::Hidden);
    for (const QString &marker : markers)
        clearMarker(dir.filePath(marker.chopped(6)), pid);
#else
    Q_UNUSED(pid);
#endif
}

/// @brief A local socket and the process that holds it (design 0136).
struct Listener
{
    QString name; ///< Its name, as --local and SONDE_LOCAL take it.
    qint64 pid = -1; ///< The process listening on it.
};

/// @brief The local sockets in the temporary directory that are this user's and that Sonde's
///        server in a live process listens on, by name (design 0136). Each is connected to and closed, with
///        nothing sent; named only if the record beside it says Sonde's server in the
///        process that holds it listens there, so a crashed copy's is left out too.
///        Unix only: on Windows a pipe has no directory, and the list is empty.
inline QList<Listener> listeners()
{
    QList<Listener> found;
#if defined(Q_OS_WIN)
    return found;
#else
    const QDir dir(QDir::tempPath());
    const QStringList names = dir.entryList(QDir::System | QDir::Hidden, QDir::Name);
    for (const QString &name : names) {
        const QByteArray path = QFile::encodeName(dir.filePath(name));
        struct stat info = { };
        if (lstat(path.constData(), &info) != 0 || !S_ISSOCK(info.st_mode)
            || info.st_uid != getuid()) {
            continue;
        }
        const qint64 marked = markedPid(dir.filePath(name));
        if (marked <= 0)
            continue; // another program's: not connected to
        sockaddr_un address = { };
        if (static_cast<std::size_t>(path.size()) >= sizeof(address.sun_path))
            continue;
        address.sun_family = AF_UNIX;
        std::memcpy(address.sun_path, path.constData(), static_cast<std::size_t>(path.size()));
        const int fd = socket(AF_UNIX, SOCK_STREAM, 0);
        if (fd < 0)
            continue;
        // Never wait on a listener whose queue is full: such a one is left out.
        const auto flags = static_cast<unsigned>(fcntl(fd, F_GETFL));
        fcntl(fd, F_SETFL, static_cast<int>(flags | static_cast<unsigned>(O_NONBLOCK)));
        fcntl(fd, F_SETFD, FD_CLOEXEC);
        qint64 pid = -1;
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): the sockets API
        if (::connect(fd, reinterpret_cast<const sockaddr *>(&address), sizeof(address)) == 0)
            pid = listenerOf(fd);
        ::close(fd);
        if (pid > 0 && marked == pid)
            found.append({ name, pid });
    }
    return found;
#endif
}

/// @brief The refusal recorded for @p name, if there is one this user wrote and the copy
///        that couldn't listen still runs; otherwise nothing.
inline std::optional<Refusal> readRefusal(const QString &name)
{
    const QString path = recordPath(name);
    if (!ownedHere(path))
        return std::nullopt;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return std::nullopt;
    const QJsonObject record = QJsonDocument::fromJson(file.read(4096)).object();
    Refusal r;
    r.pid = record.value(QStringLiteral("pid")).toInteger(-1);
    r.holder = record.value(QStringLiteral("holder")).toInteger(-1);
    r.at = QDateTime::fromString(record.value(QStringLiteral("at")).toString(), Qt::ISODate);
    if (r.pid <= 0 || !r.at.isValid() || !isAlive(r.pid))
        return std::nullopt;
    return r;
}

/// @brief "pid 1180 (/build/bin/dolphin) couldn't listen on the socket 'kde-mcp' at
///        12:03:41: another process held it.", for @p r and @p socket, the socket as quoted.
inline QString refusalSentence(const Refusal &r, const QString &socket)
{
    return QStringLiteral("%1 couldn't listen on the socket %2 at %3: another process held it.")
            .arg(describe(r.pid), socket, r.at.toLocalTime().toString(QStringLiteral("HH:mm:ss")));
}

} // namespace Sonde::LocalName
