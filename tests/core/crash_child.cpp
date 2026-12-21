/// @file crash_child.cpp
/// @brief A program that listens on a local socket and then crashes, for the crash record's
///        tests (design 0139). `crash_child NAME [chain FILE]`: with chain, it installs a
///        SIGSEGV handler of its own first, which writes FILE, as KCrash would its report.

#include <sonde/server.h>

#include <QtCore/QCoreApplication>
#include <QtCore/QFile>
#include <QtCore/QTimer>

#include <algorithm>
#include <csignal>
#include <cstring>

#if !defined(Q_OS_WIN)
#  include <fcntl.h>
#  include <unistd.h>
#endif

namespace {

#if !defined(Q_OS_WIN)
/// @brief Where the application's own handler writes, NUL-terminated.
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables, modernize-avoid-c-arrays, cppcoreguidelines-avoid-c-arrays)
char g_chainFile[1024] = { };

/// @brief The application's own handler: says that it ran, and returns.
void ownHandler(int /*sig*/)
{
    const int fd = ::open(g_chainFile, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd >= 0) {
        (void)::write(fd, "chained\n", 8);
        ::close(fd);
    }
}
#endif

/// @brief Where the crash is: its name is looked for in the record's frames.
Q_NEVER_INLINE void sondeCrashChildFaults()
{
    volatile int *nothing = nullptr;
    *nothing = 1; // NOLINT(clang-analyzer-core.NullDereference): the point of the program
}

} // namespace

/// @brief Listens, lets the event loop turn, then crashes.
int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    const QStringList args = QCoreApplication::arguments();
    if (args.size() < 2)
        return 2;
#if !defined(Q_OS_WIN)
    if (args.size() == 4 && args.at(2) == QLatin1String("chain")) {
        const QByteArray file = QFile::encodeName(args.at(3));
        std::memcpy(static_cast<char *>(g_chainFile), file.constData(),
                    std::min<std::size_t>(static_cast<std::size_t>(file.size()),
                                          sizeof(g_chainFile) - 1));
        (void)std::signal(SIGSEGV, ownHandler);
    }
#endif
    Sonde::Server server;
    if (!server.listenLocal(args.at(1)))
        return 3;
    // After the turn on which the crash record's handler is installed.
    QTimer::singleShot(50, &app, [] { sondeCrashChildFaults(); });
    return QCoreApplication::exec();
}
