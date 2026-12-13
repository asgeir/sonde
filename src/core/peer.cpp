/// @file peer.cpp
/// @brief The peer-process lookups of peer_p.h, for each platform.

#include "peer_p.h"

#include "localname_p.h"

#include <QtCore/QFile>
#include <QtCore/QFileInfo>

#include <array>

#if defined(Q_OS_WIN)
#  include <qt_windows.h>
#  include <tlhelp32.h>
#elif defined(Q_OS_LINUX)
#  include <sys/socket.h>
#elif defined(Q_OS_MACOS)
#  include <libproc.h>
#  include <sys/proc_info.h>
#  include <sys/socket.h>
#  include <sys/un.h>
#endif

namespace Sonde::Peer {

#if defined(Q_OS_LINUX)

qint64 localSocketPeer(qintptr descriptor)
{
    ucred credentials{ };
    socklen_t size = sizeof(credentials);
    if (getsockopt(static_cast<int>(descriptor), SOL_SOCKET, SO_PEERCRED, &credentials, &size) != 0
        || credentials.pid <= 0) {
        return -1;
    }
    return credentials.pid;
}

qint64 parentOf(qint64 pid)
{
    if (pid <= 0)
        return -1;
    QFile f(QStringLiteral("/proc/%1/stat").arg(pid));
    if (!f.open(QIODevice::ReadOnly))
        return -1;
    // After the command's name, which may hold spaces and parentheses: the state, then the
    // parent's id.
    const QByteArray text = f.readAll();
    const QList<QByteArray> fields = text.mid(text.lastIndexOf(')') + 2).split(' ');
    bool ok = false;
    const qint64 parent = fields.size() > 1 ? fields.at(1).toLongLong(&ok) : -1;
    return ok && parent > 0 ? parent : -1;
}

#elif defined(Q_OS_MACOS)

qint64 localSocketPeer(qintptr descriptor)
{
    pid_t pid = 0;
    socklen_t size = sizeof(pid);
    if (getsockopt(static_cast<int>(descriptor), SOL_LOCAL, LOCAL_PEERPID, &pid, &size) != 0
        || pid <= 0) {
        return -1;
    }
    return pid;
}

qint64 parentOf(qint64 pid)
{
    if (pid <= 0)
        return -1;
    proc_bsdinfo info{ };
    const int size = proc_pidinfo(static_cast<int>(pid), PROC_PIDTBSDINFO, 0, &info,
                                  static_cast<int>(sizeof(info)));
    return size == static_cast<int>(sizeof(info)) && info.pbi_ppid > 0 ? info.pbi_ppid : -1;
}

#elif defined(Q_OS_WIN)

qint64 localSocketPeer(qintptr descriptor)
{
    ULONG pid = 0;
    // NOLINTNEXTLINE(performance-no-int-to-ptr): QLocalSocket's descriptor is the pipe's HANDLE
    if (!GetNamedPipeClientProcessId(reinterpret_cast<HANDLE>(descriptor), &pid) || pid == 0)
        return -1;
    return pid;
}

qint64 parentOf(qint64 pid)
{
    if (pid <= 0)
        return -1;
    const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE)
        return -1;
    PROCESSENTRY32W entry{ };
    entry.dwSize = sizeof(entry);
    qint64 parent = -1;
    for (BOOL more = Process32FirstW(snapshot, &entry); more;
         more = Process32NextW(snapshot, &entry)) {
        if (entry.th32ProcessID == static_cast<DWORD>(pid)) {
            parent = entry.th32ParentProcessID > 0 ? entry.th32ParentProcessID : -1;
            break;
        }
    }
    CloseHandle(snapshot);
    return parent;
}

#else

qint64 localSocketPeer(qintptr)
{
    return -1;
}

qint64 parentOf(qint64)
{
    return -1;
}

#endif

QString executableOf(qint64 pid)
{
    return LocalName::executableOf(pid);
}

} // namespace Sonde::Peer
