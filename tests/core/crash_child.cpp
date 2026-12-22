/// @file crash_child.cpp
/// @brief A program that listens on a local socket and then crashes, for the crash record's
///        tests (design 0139). `crash_child NAME [chain FILE | repair | moved |
///        flagged | link TARGET RECORD | once FILE]`: with chain, it
///        installs a SIGSEGV handler of its own first, which writes FILE and puts back the
///        default action, as KCrash would; with repair, one that repairs the fault, so that
///        the program goes on and ends with 0, as a language runtime's does; with moved, it
///        listens on another name first; with flagged, the default action has SA_SIGINFO; with
///        link, RECORD is a link to TARGET when it crashes; with once,
///        as chain, with a handler installed for one signal (SA_RESETHAND) that only returns.

#include <sonde/server.h>

#include <QtCore/QCoreApplication>
#include <QtCore/QFile>
#include <QtCore/QTimer>

#include <algorithm>
#include <csignal>
#include <cstring>

#if !defined(Q_OS_WIN)
#  include <fcntl.h>
#  include <sys/mman.h>
#  include <unistd.h>
#endif
#if defined(Q_OS_LINUX)
#  include <dlfcn.h>
#  include <execinfo.h>
#endif

#if defined(Q_OS_LINUX)
namespace {
/// @brief What backtrace() does here: 'f' faults, 'h' never returns, else as libc's.
char g_unwinder = 0; // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
} // namespace

/// @brief libc's backtrace(), which Sonde's handler calls, made to go wrong as on a broken
///        stack (SONDE_TEST_UNWINDER=fault) or a lock that is held (=hang).
extern "C" int backtrace(void **array, int size)
{
    if (g_unwinder == 'f')
        *static_cast<volatile int *>(nullptr) = 2; // NOLINT(clang-analyzer-core.NullDereference)
    while (g_unwinder == 'h')
        ::pause();
    using Backtrace = int (*)(void **, int);
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): dlsym()'s way
    static const auto real = reinterpret_cast<Backtrace>(::dlsym(RTLD_NEXT, "backtrace"));
    return real(array, size);
}
#endif

namespace {

#if !defined(Q_OS_WIN)
/// @brief Where the application's own handler writes, NUL-terminated.
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables, modernize-avoid-c-arrays, cppcoreguidelines-avoid-c-arrays)
char g_chainFile[1024] = { };

/// @brief The application's own handler: says that it ran, and lets the fault end it.
void ownHandler(int /*sig*/)
{
    (void)std::signal(SIGSEGV, SIG_DFL);

    const int fd = ::open(g_chainFile, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd >= 0) {
        (void)::write(fd, "chained\n", 8);
        ::close(fd);
    }
}

/// @brief A handler for one signal only: adds a line, and returns.
void onceHandler(int /*sig*/)
{
    const int fd = ::open(g_chainFile, O_WRONLY | O_CREAT | O_APPEND, 0600);
    if (fd >= 0) {
        (void)::write(fd, "once\n", 5);
        ::close(fd);
    }
}

/// @brief A page that can't be written until repairingHandler() has run.
void *g_page = nullptr; // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

/// @brief The size of g_page.
constexpr std::size_t kPageSize = 16384;

/// @brief A handler that repairs the fault: the instruction then works.
void repairingHandler(int /*sig*/)
{
    (void)::mprotect(g_page, kPageSize, PROT_READ | PROT_WRITE);
}

/// @brief Writes to g_page, which faults and is repaired, three times, then ends with 0.
void faultAndGoOn()
{
    for (int i = 0; i < 3; ++i) {
        (void)::mprotect(g_page, kPageSize, PROT_NONE);
        *static_cast<volatile int *>(g_page) = i;
    }
    QCoreApplication::exit(0);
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
    const bool once = args.value(2) == QLatin1String("once");
    if (args.size() == 4 && (once || args.at(2) == QLatin1String("chain"))) {
        const QByteArray file = QFile::encodeName(args.at(3));
        std::memcpy(static_cast<char *>(g_chainFile), file.constData(),
                    std::min<std::size_t>(static_cast<std::size_t>(file.size()),
                                          sizeof(g_chainFile) - 1));
        struct sigaction own = { };
        own.sa_handler = once ? onceHandler : ownHandler;
        // int or unsigned, by platform.
        const auto asFlags = [](auto flag) { return static_cast<int>(flag); };
        own.sa_flags = once ? asFlags(SA_RESETHAND) : 0;
        for (const int sig : { SIGSEGV, SIGBUS })
            (void)::sigaction(sig, &own, nullptr);
    }
    if (args.value(2) == QLatin1String("flagged")) {
        struct sigaction defaults = { };
        defaults.sa_handler = SIG_DFL;
        defaults.sa_flags = SA_SIGINFO;
        (void)::sigaction(SIGSEGV, &defaults, nullptr);
    }
    const bool repair = args.value(2) == QLatin1String("repair");
    if (repair) {
        g_page = ::mmap(nullptr, kPageSize, PROT_NONE, MAP_PRIVATE | MAP_ANON, -1, 0);
        // macOS gives this fault as SIGBUS.
        (void)std::signal(SIGSEGV, repairingHandler);
        (void)std::signal(SIGBUS, repairingHandler);
        QTimer::singleShot(50, &app, faultAndGoOn);
    }
#endif
    Sonde::Server server;
    if (args.value(2) == QLatin1String("moved")
        && !server.listenLocal(args.at(1) + QStringLiteral("-old"))) {
        return 3;
    }
    if (!server.listenLocal(args.at(1)))
        return 3;
#if !defined(Q_OS_WIN)
    if (repair)
        return QCoreApplication::exec();
#endif
    // After the turn on which the crash record's handler is installed.
    QTimer::singleShot(50, &app, [&args] {
        if (args.size() == 5 && args.at(2) == QLatin1String("link"))
            QFile::link(args.at(3), args.at(4));
#if defined(Q_OS_LINUX)
        g_unwinder = qEnvironmentVariable("SONDE_TEST_UNWINDER").toLatin1().append('\0').at(0);
#endif
        sondeCrashChildFaults();
    });
    return QCoreApplication::exec();
}
