/// @file crash_child.cpp
/// @brief A program that listens on a local socket and then crashes, for the crash record's
///        tests (design 0139). `crash_child NAME [chain FILE | repair | moved |
///        flagged | sent | fullpipe | reused FILE | lingers | link TARGET RECORD | once FILE]`: with chain, it
///        installs a SIGSEGV handler of its own first, which writes FILE and puts back the
///        default action, as KCrash would; with repair, one that repairs the fault, so that
///        the program goes on and ends with 0, as a language runtime's does; with moved, it
///        listens on another name first; with flagged, the default action has SA_SIGINFO; with
///        fullpipe, standard error is a pipe that is full; with reused, FILE is open in its
///        place when it crashes; with lingers, its own handler closes every file and runs on; with
///        sent, it sends itself SIGSEGV instead of faulting, and ends with 0 if it lives; with
///        link, RECORD is a link to TARGET when it crashes; with once,
///        as chain, with a handler installed for one signal (SA_RESETHAND) that only returns.
///        On Linux, `NAME (frames | overflow | badstack | smash | null | text) FILE` too, each
///        with a handler of its own as with chain (design 0147): frames, whose handler
///        writes the stack as libc's backtrace() has it; overflow, which calls itself until
///        the stack ends; badstack, with a stack pointer to nothing; smash, which overwrites
///        its callers' frames; null, which calls a null function; text, with a text on the
///        stack.

#include <sonde/server.h>

#include <QtCore/QCoreApplication>
#include <QtCore/QFile>
#include <QtCore/QTimer>

#include <algorithm>
#include <array>
#include <csignal>
#include <cstring>

#if !defined(Q_OS_WIN)
#  include <fcntl.h>
#  include <poll.h>
#  include <sys/mman.h>
#  include <unistd.h>
#endif
#if defined(Q_OS_LINUX)
#  include <execinfo.h>
#endif

// What breaks its own stack can't be instrumented by a sanitizer.
#if defined(__clang__) || defined(__GNUC__)
#  define SONDE_NOT_INSTRUMENTED __attribute__((no_sanitize("address", "thread", "undefined")))
#else
#  define SONDE_NOT_INSTRUMENTED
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

/// @brief A handler that closes every file and doesn't return for a minute, as a crash reporter
///        that has started another program may.
void lingeringHandler(int /*sig*/)
{
    for (int fd = 0; fd < 256; ++fd)
        ::close(fd);
    (void)::poll(nullptr, 0, 60'000);
    ::_exit(1);
}

/// @brief Makes standard error a pipe with no room left.
void fillStandardError()
{
    std::array<int, 2> ends{ };
    if (::pipe(ends.data()) != 0)
        return;
    const int flags = ::fcntl(ends.back(), F_GETFL);
    // NOLINTNEXTLINE(hicpp-signed-bitwise,bugprone-signed-bitwise): as fcntl() takes them
    (void)::fcntl(ends.back(), F_SETFL, flags | O_NONBLOCK);
    while (::write(ends.back(), "x", 1) == 1) { }
    (void)::fcntl(ends.back(), F_SETFL, flags);
    (void)::dup2(ends.back(), STDERR_FILENO);
}

/// @brief Opens @p file as standard error's number, as a program that closed that may.
void reuseStandardError(const QString &file)
{
    const int fd = ::open(QFile::encodeName(file).constData(), O_WRONLY | O_CREAT, 0600);
    if (fd >= 0)
        (void)::dup2(fd, STDERR_FILENO);
}

/// @brief Sends this process a fault's signal, and exits normally if it doesn't end it.
void sendTheSignal()
{
    (void)::kill(::getpid(), SIGSEGV);
    QTimer::singleShot(200, qApp, [] { QCoreApplication::exit(0); });
}

/// @brief What the way to crash @p way needs before the server listens, for the log's tests.
void prepareLog(const QString &way)
{
    if (way == QLatin1String("fullpipe"))
        fillStandardError();
    if (way == QLatin1String("lingers")) {
        for (const int sig : { SIGSEGV, SIGBUS })
            (void)std::signal(sig, lingeringHandler);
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

#if defined(Q_OS_LINUX)
/// @brief The application's own handler: writes the addresses of the stack to g_chainFile, as
///        libc's backtrace() has them, and lets the fault end it.
void backtraceHandler(int /*sig*/)
{
    (void)std::signal(SIGSEGV, SIG_DFL);
    std::array<void *, 100> frames{ };
    const int n = ::backtrace(frames.data(), static_cast<int>(frames.size()));
    const int fd = ::open(g_chainFile, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd >= 0) {
        (void)::write(fd, static_cast<const void *>(frames.data()),
                      static_cast<std::size_t>(n) * sizeof(void *));
        ::close(fd);
    }
}

/// @brief How deep sondeCrashChildRecurses() goes: more than any stack has room for. Volatile,
///        so that no compiler sees a recursion without an end.
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
volatile int g_deepest = 1'000'000'000;

/// @brief Calls itself until the stack ends; the results are used so that no call is a jump.
// NOLINTNEXTLINE(misc-no-recursion): the point of it
SONDE_NOT_INSTRUMENTED Q_NEVER_INLINE int sondeCrashChildRecurses(int depth)
{
    std::array<volatile char, 256> room; // NOLINT(cppcoreguidelines-pro-type-member-init)
    room.front() = static_cast<char>(depth);
    if (depth == g_deepest)
        return 0;
    return sondeCrashChildRecurses(depth + 1) + room.front();
}

/// @brief Points the stack pointer to nothing, and uses it.
SONDE_NOT_INSTRUMENTED Q_NEVER_INLINE void sondeCrashChildLosesItsStack()
{
#  if defined(Q_PROCESSOR_X86_64)
    asm volatile("movq $64, %rsp\n\tpushq %rax"); // NOLINT(portability-no-assembler)
#  elif defined(Q_PROCESSOR_ARM_64)
    // NOLINTNEXTLINE(portability-no-assembler)
    asm volatile("mov x9, #64\n\tmov sp, x9\n\tstr x9, [sp]" : : : "x9");
#  endif
}

/// @brief Overwrites its own frame and those above it, then faults.
SONDE_NOT_INSTRUMENTED Q_NEVER_INLINE void sondeCrashChildSmashesItsStack()
{
    auto *at = static_cast<volatile unsigned char *>(__builtin_frame_address(0));
    for (int i = 0; i < 2048; ++i)
        at[i] = 0x41; // NOLINT(cppcoreguidelines-pro-bounds-pointer-arithmetic)
    *static_cast<volatile int *>(nullptr) = 1; // NOLINT(clang-analyzer-core.NullDereference)
}

/// @brief Calls a function that is null.
Q_NEVER_INLINE int sondeCrashChildCallsNull()
{
    int (*volatile nothing)() = nullptr;
    return nothing() + 1; // so that the call isn't a jump
}

/// @brief Faults with a text in its frame.
Q_NEVER_INLINE void sondeCrashChildHoldsText()
{
    std::array<volatile char, 64> text; // NOLINT(cppcoreguidelines-pro-type-member-init)
    constexpr const char *kText = "correct horse battery staple, correct horse battery staple";
    for (std::size_t i = 0; i <= std::strlen(kText); ++i)
        text.at(i) = kText[i]; // NOLINT(cppcoreguidelines-pro-bounds-pointer-arithmetic)
    // NOLINTNEXTLINE(clang-analyzer-core.NullDereference): the point of it
    *static_cast<volatile char *>(nullptr) = text.front();
}

/// @brief Crashes in the way @p how names; returns if it names none of these.
void crashAs(const QString &how)
{
    if (how == QLatin1String("overflow")) {
        (void)sondeCrashChildRecurses(0);
    } else if (how == QLatin1String("badstack")) {
        sondeCrashChildLosesItsStack();
    } else if (how == QLatin1String("smash")) {
        sondeCrashChildSmashesItsStack();
    } else if (how == QLatin1String("null")) {
        (void)sondeCrashChildCallsNull();
    } else if (how == QLatin1String("text")) {
        sondeCrashChildHoldsText();
    }
}

/// @brief Whether @p how is a way to crash that this program has on Linux only.
bool isLinuxWay(const QString &how)
{
    static const QStringList ways{ QStringLiteral("frames"),   QStringLiteral("overflow"),
                                   QStringLiteral("badstack"), QStringLiteral("smash"),
                                   QStringLiteral("null"),     QStringLiteral("text") };
    return ways.contains(how);
}

/// @brief Installs the application's own handler for @p how, on a stack of its own, as the
///        thread's may be gone; it writes to @p file.
void installLinuxHandler(const QString &how, const QString &file)
{
    alignas(16) static std::array<char, 65536> stack{ };
    stack_t other = { };
    other.ss_sp = stack.data();
    other.ss_size = stack.size();
    (void)::sigaltstack(&other, nullptr);
    std::array<void *, 4> warm{ }; // backtrace() loads libgcc on its first call
    (void)::backtrace(warm.data(), static_cast<int>(warm.size()));
    const QByteArray name = QFile::encodeName(file);
    qstrncpy(static_cast<char *>(g_chainFile), name.constData(), sizeof(g_chainFile));
    struct sigaction own = { };
    own.sa_handler = how == QLatin1String("frames") ? backtraceHandler : ownHandler;
    own.sa_flags = SA_ONSTACK;
    for (const int sig : { SIGSEGV, SIGBUS })
        (void)::sigaction(sig, &own, nullptr);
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
#  if defined(Q_OS_LINUX)
    if (args.size() == 4 && isLinuxWay(args.at(2)))
        installLinuxHandler(args.at(2), args.at(3));
#  endif
    if (args.value(2) == QLatin1String("flagged")) {
        struct sigaction defaults = { };
        defaults.sa_handler = SIG_DFL;
        defaults.sa_flags = SA_SIGINFO;
        (void)::sigaction(SIGSEGV, &defaults, nullptr);
    }
    prepareLog(args.value(2));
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
        crashAs(args.value(2));
#endif
#if !defined(Q_OS_WIN)
        if (args.value(2) == QLatin1String("reused"))
            reuseStandardError(args.value(3));
        if (args.value(2) == QLatin1String("sent")) {
            sendTheSignal();
            return;
        }
#endif
        sondeCrashChildFaults();
    });
    return QCoreApplication::exec();
}
