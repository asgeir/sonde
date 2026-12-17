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
#include <QtCore/QString>

#include <array>
#include <cstdio>
#include <optional>

#if defined(Q_OS_WIN)
#  include <qt_windows.h>
#else
#  include <sys/socket.h>
#  include <cerrno>
#  include <csignal>
#  include <unistd.h>
#  include <sys/un.h>
#  if defined(Q_OS_MACOS)
#    include <libproc.h>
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

/// @brief Whether process @p pid exists (one of another user's counts).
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
    return kill(static_cast<pid_t>(pid), 0) == 0 || errno == EPERM;
#endif
}

/// @brief "pid 1127 (/build/bin/dolphin)", or "pid 1127" if its program can't be learnt.
inline QString describe(qint64 pid)
{
    const QString program = executableOf(pid);
    return program.isEmpty() ? QStringLiteral("pid %1").arg(pid)
                             : QStringLiteral("pid %1 (%2)").arg(pid).arg(program);
}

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
    const QString path = QDir::isAbsolutePath(name) ? name : QDir::tempPath() + u'/' + name;
    const qsizetype length = QFile::encodeName(path).size();
    // The address ends with a 0 byte.
    constexpr qsizetype kMaxPath = sizeof(sockaddr_un::sun_path) - 1;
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

/// @brief Records that process @p pid couldn't listen on @p name, which @p holder holds (-1
///        if unknown). Only numbers go in the file: a reader shows nothing it says as text.
///        Written to a file of its own, made new (O_EXCL, which no link satisfies), then
///        renamed over the record: rename replaces a link planted there rather than writing
///        through it, as QSaveFile would. One another user owns in a sticky directory such
///        as /tmp can't be replaced, and stays.
inline void writeRefusal(const QString &name, qint64 pid, qint64 holder)
{
    const QString path = recordPath(name);
    const QString part = path + QStringLiteral(".%1.part").arg(pid);
    QFile file(part);
    if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly))
        return;
    file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    const QJsonObject record{
        { QStringLiteral("pid"), pid },
        { QStringLiteral("holder"), holder },
        { QStringLiteral("at"), QDateTime::currentDateTimeUtc().toString(Qt::ISODate) },
    };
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
