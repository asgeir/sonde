/// @file crash_child.cpp
/// @brief A program that listens on a local socket and then crashes, for the crash record's
///        tests (design 0139). `crash_child NAME [chain FILE | repair | moved |
///        flagged | sent | sentbusy | fullpipe | reused FILE | lingers | link TARGET RECORD | once FILE]`: with chain, it
///        installs a SIGSEGV handler of its own first, which writes FILE and puts back the
///        default action, as KCrash would; with repair, one that repairs the fault, so that
///        the program goes on and ends with 0, as a language runtime's does; with moved, it
///        listens on another name first; with flagged, the default action has SA_SIGINFO; with
///        fullpipe, standard error is a pipe that is full; with reused, FILE is open in its
///        place when it crashes; with lingers, its own handler closes every file and runs on; with
///        sent, it sends itself SIGSEGV instead of faulting, and ends with 0 if it lives; with
///        sentbusy, as sent, but the signal comes from another thread while this one runs on
///        after a page fault; with
///        link, RECORD is a link to TARGET when it crashes; with once,
///        as chain, with a handler installed for one signal (SA_RESETHAND) that only returns.
///        `NAME order WHERE EARLIER OWN CRASH FILE` has up to two handlers of its own, which
///        add their names to FILE (design 0155): see runInOrder().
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
#include <atomic>
#include <csetjmp>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <thread>
#include <vector>

#if !defined(Q_OS_WIN)
#  include <fcntl.h>
#  include <poll.h>
#  include <pthread.h>
#  include <sys/mman.h>
#  include <unistd.h>
#endif
#if defined(Q_OS_LINUX)
#  include <execinfo.h>
#endif

/// @def SONDE_NOT_INSTRUMENTED
/// @brief What breaks its own stack can't be instrumented by a sanitizer.
#if defined(__clang__) || defined(__GNUC__)
#  define SONDE_NOT_INSTRUMENTED __attribute__((no_sanitize("address", "thread", "undefined")))
#else
#  define SONDE_NOT_INSTRUMENTED
#endif

/// @def SONDE_OUTSIDE_SANITIZER
/// @brief Code in which a sanitizer's runtime is never entered, not even for an atomic or the
///        function's entry, as it is under Clang's no_sanitize: Clang's attribute for that, or
///        else no_sanitize.
#if defined(__has_attribute)
#  if __has_attribute(disable_sanitizer_instrumentation)
#    define SONDE_OUTSIDE_SANITIZER __attribute__((disable_sanitizer_instrumentation))
#  endif
#endif
#if !defined(SONDE_OUTSIDE_SANITIZER)
#  if defined(__clang__) || defined(__GNUC__)
#    define SONDE_OUTSIDE_SANITIZER __attribute__((no_sanitize("address", "thread", "undefined")))
#  else
#    define SONDE_OUTSIDE_SANITIZER
#  endif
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

/// @brief Set once the main thread has taken its page fault, for sendWhileBusy(). A plain bool
///        with the compiler's atomic built-ins: std::atomic's functions may be called, and
///        instrumented, where faultAndSpin() must call nothing.
bool g_faulted = false; // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

/// @brief Set once the signal is sent to the main thread, for sendWhileBusy(); as g_faulted.
bool g_sent = false; // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

/// @brief Takes a page fault on @p page, says so in g_faulted, and runs on in its own code until
///        the signal is sent, and some time after. It calls nothing, and no sanitizer instruments
///        it, not even its atomics: under ThreadSanitizer the signal would otherwise come while
///        the thread is in TSan's runtime, holding its lock (as in its clock_gettime()), and the
///        handler's first atomic would wait for that lock for ever.
SONDE_OUTSIDE_SANITIZER void faultAndSpin(volatile char *page)
{
    page[0] = 1; // the fault: the last time this thread enters the kernel before the signal
    __atomic_store_n(&g_faulted, true, __ATOMIC_SEQ_CST);
    while (!__atomic_load_n(&g_sent, __ATOMIC_SEQ_CST)) { }
    // The signal is pending, and comes at the next interrupt: a second or so of turns, counted,
    // as reading the clock is a call, is far longer than that.
    constexpr std::uint64_t kTurns = 1'000'000'000;
    for (volatile std::uint64_t turn = 0; turn < kTurns; turn = turn + 1) { }
}

/// @brief Sends the main thread SIGSEGV from another thread while it runs on in its own code,
///        with a page fault the last thing that took it into the kernel, as when another
///        process sends it to a busy application. Exits normally if the signal doesn't end it.
void sendWhileBusy()
{
    __atomic_store_n(&g_faulted, false, __ATOMIC_SEQ_CST);
    __atomic_store_n(&g_sent, false, __ATOMIC_SEQ_CST);
    const pthread_t main = ::pthread_self();
    std::thread sender([main] {
        while (!__atomic_load_n(&g_faulted, __ATOMIC_SEQ_CST))
            std::this_thread::yield();
        (void)::pthread_kill(main, SIGSEGV);
        __atomic_store_n(&g_sent, true, __ATOMIC_SEQ_CST);
    });
    sender.detach();
    constexpr std::size_t kSize = 16384;
    faultAndSpin(static_cast<volatile char *>(
            ::mmap(nullptr, kSize, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0)));
    std::_Exit(0);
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

#if !defined(Q_OS_WIN)
/// @brief Installs the application's own handler for the ways chain and once of @p args.
void installChained(const QStringList &args)
{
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
}

/// @brief What the handlers of runInOrder() do, and the action before the later one.
struct Order
{
    QByteArray earlier; ///< What the earlier handler does.
    QByteArray own; ///< What the later one does.
    struct sigaction before = { }; ///< The action there was before the later one.
    void (*signalBefore)(int) = nullptr; ///< The same, as signal() returned it.
    sigjmp_buf back = { }; ///< Where the earlier one jumps to.
    std::atomic<int> calls{ 0 }; ///< How often a handler was called.
};
/// @brief What runInOrder() was asked for.
Order g_order; // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

/// @brief Adds @p line to g_chainFile. Ends the program with 77 if handlers call each other for
///        ever.
void addLine(const char *line)
{
    const int fd = ::open(g_chainFile, O_WRONLY | O_CREAT | O_APPEND, 0600);
    if (fd >= 0) {
        (void)::write(fd, line, std::strlen(line));
        ::close(fd);
    }
    if (++g_order.calls > 20)
        ::_exit(77);
}

/// @brief The handler that was there first: repairs the fault, jumps out of it, runs an event
///        loop and exits, or lets the fault end the program.
void earlierHandler(int sig)
{
    addLine("earlier\n");
    if (g_order.earlier == "logs")
        return;
    if (g_order.earlier == "repairs") {
        repairingHandler(sig);
    } else if (g_order.earlier == "jumps") {
        siglongjmp(g_order.back, 1);
    } else if (g_order.earlier == "spins") {
        QCoreApplication::processEvents();
        ::_exit(1);
    } else {
        (void)std::signal(sig, SIG_DFL);
    }
}

/// @brief The later one: does as its name in g_order says.
// NOLINTNEXTLINE(misc-const-correctness): sa_sigaction's type
void laterHandler(int sig, siginfo_t *info, void *context)
{
    addLine("own\n");
    const struct sigaction &before = g_order.before;
    // NOLINTBEGIN(cppcoreguidelines-pro-type-union-access): as sigaction() has it
    const bool isDefault = before.sa_handler == SIG_DFL;
    // int or unsigned, by platform.
    const bool takesInfo = (static_cast<unsigned>(before.sa_flags) & unsigned{ SA_SIGINFO }) != 0;
    if (g_order.own == "nests")
        (void)::raise(SIGFPE);
    if (g_order.own == "callsAndEnds") {
        before.sa_sigaction(sig, info, context);
        (void)std::signal(sig, SIG_DFL);
        (void)::raise(sig);
        return;
    }
    if (g_order.own == "repairs") {
        repairingHandler(sig);
    } else if (g_order.own == "restores") {
        (void)::sigaction(sig, &before, nullptr);
    } else if (g_order.own == "restoresAndRaises") {
        (void)::sigaction(sig, &before, nullptr);
        (void)::raise(sig);
    } else if (g_order.own == "ends" || g_order.own == "nests" || isDefault) {
        (void)std::signal(sig, SIG_DFL);
        (void)::raise(sig);
    } else if (takesInfo) {
        before.sa_sigaction(sig, info, context);
    } else {
        before.sa_handler(sig);
    }
    // NOLINTEND(cppcoreguidelines-pro-type-union-access)
}

/// @brief The later one, installed with signal(), which gives only the function before it.
void plainHandler(int sig)
{
    addLine("own\n");
    if (g_order.own == "signalsAndRaises" || g_order.signalBefore == SIG_DFL) {
        (void)std::signal(sig, g_order.signalBefore);
        (void)::raise(sig);
    } else {
        g_order.signalBefore(sig);
    }
}

/// @brief Installs the later handler, unless it is "none". Installed again, it keeps the one
///        before it, unless that is itself.
void installLater()
{
    if (g_order.own == "none")
        return;
    if (g_order.own.startsWith("signals")) {
        for (const int sig : { SIGBUS, SIGSEGV }) {
            auto *const before = std::signal(sig, plainHandler);
            if (before != plainHandler)
                g_order.signalBefore = before;
        }
        return;
    }
    if (g_order.own == "nests")
        (void)std::signal(SIGFPE, [](int) { addLine("other\n"); });
    struct sigaction own = { };
    own.sa_sigaction = laterHandler; // NOLINT(cppcoreguidelines-pro-type-union-access)
    own.sa_flags = SA_SIGINFO;
    for (const int sig : { SIGBUS, SIGSEGV }) {
        struct sigaction before = { };
        (void)::sigaction(sig, &own, &before);
        if (before.sa_handler != own.sa_handler) // NOLINT(cppcoreguidelines-pro-type-union-access)
            g_order.before = before;
    }
}

/// @brief Removes the later handler again if it is "removed", then faults three times, if the
///        program lives.
void crashInOrder()
{
    if (g_order.own == "removed") {
        for (const int sig : { SIGBUS, SIGSEGV })
            (void)::sigaction(sig, &g_order.before, nullptr);
    }
    if (g_order.earlier != "jumps") {
        faultAndGoOn();
        return;
    }
    for (volatile int i = 0; i < 3; i = i + 1) {
        // NOLINTNEXTLINE(cert-err52-cpp, modernize-avoid-setjmp-longjmp): what is tested
        if (sigsetjmp(g_order.back, 1) == 0)
            *static_cast<volatile int *>(g_page) = 1;
    }
    QCoreApplication::exit(0);
}

/// @brief With `order WHERE EARLIER OWN CRASH FILE` as @p args from 2: installs a handler that
///        EARLIER names (none, ends, repairs, jumps, spins, logs, ignored: SIG_IGN), and one that OWN names, before or
///        after the server listens, or both, as WHERE says (before, after, twice); then crashInOrder() before the event loop,
///        in it, or both, as CRASH says (start, loop, both), and ends with 0. OWN is none;
///        repairs; what it does with the one before (restores, restoresAndRaises, calls); ends,
///        nests (which has another signal repaired meanwhile, and ends); removed (gone before
///        the crash); or signalsAndRaises or signalsAndCalls, which use signal().
///        With CRASH threads, four threads fault at once.
int runInOrder(QCoreApplication &app, const QStringList &args)
{
    g_order.earlier = args.at(4).toLatin1();
    g_order.own = args.at(5).toLatin1();
    qstrncpy(static_cast<char *>(g_chainFile), QFile::encodeName(args.at(7)).constData(),
             sizeof(g_chainFile));
    g_page = ::mmap(nullptr, kPageSize, PROT_NONE, MAP_PRIVATE | MAP_ANON, -1, 0);
    // Not a sanitizer's own, whose abort() would be a second crash to record.
    for (const int sig : { SIGBUS, SIGSEGV })
        (void)std::signal(sig, g_order.earlier == "none" ? SIG_DFL : earlierHandler);
    if (g_order.earlier == "ignored") {
        for (const int sig : { SIGBUS, SIGSEGV })
            (void)std::signal(sig, SIG_IGN);
    }
    if (args.at(3) != QLatin1String("after"))
        installLater();
    Sonde::Server server;
    if (!server.listenLocal(args.at(1)))
        return 3;
    if (args.at(3) != QLatin1String("before"))
        installLater();
    if (args.at(6) == QLatin1String("threads")) {
        std::atomic<bool> go{ false };
        std::vector<std::thread> threads;
        threads.reserve(4);
        for (int i = 0; i < 4; ++i) {
            threads.emplace_back([&go, i] {
                while (!go.load()) { }
                // Each its own place in the page.
                *std::next(static_cast<volatile int *>(g_page), i) = 1;
            });
        }
        go.store(true);
        for (std::thread &thread : threads)
            thread.join();
        return 0;
    }
    if (args.at(6) != QLatin1String("loop"))
        crashInOrder();
    if (args.at(6) == QLatin1String("start"))
        return 0;
    // After the turn on which Sonde's handlers are installed again.
    QTimer::singleShot(20, &app, crashInOrder);
    return QCoreApplication::exec();
}
#endif

/// @brief Where the crash is: its name is looked for in the record's frames.
Q_NEVER_INLINE void sondeCrashChildFaults()
{
    // The pointer is volatile too: a compiler that knows it is null may leave the call out.
    volatile int *volatile nothing = nullptr;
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
    if (args.size() == 8 && args.at(2) == QLatin1String("order"))
        return runInOrder(app, args);
    installChained(args);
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
        if (args.value(2) == QLatin1String("sentbusy"))
            sendWhileBusy();
#endif
        sondeCrashChildFaults();
    });
    return QCoreApplication::exec();
}
