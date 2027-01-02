/// @file stackcapture.cpp
/// @brief Private: Sonde::Detail::StackCapture, FrameNamer and formatSamples() (design 0016).

#include "stackcapture_p.h"
#include "demangle_p.h"
#include "ehunwind_p.h"
#include "elfsymbols_p.h"
#include "librarymodule_p.h"

#include <QtCore/QHash>
#include <QtCore/QScopeGuard>
#include <QtCore/QCoreApplication>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QMap>
#include <QtCore/QRegularExpression>
#include <QtCore/QStringList>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <iterator>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

#if defined(Q_OS_LINUX) || defined(Q_OS_MACOS)
#  include <dlfcn.h>
#  include <pthread.h>
#endif

#if defined(Q_OS_LINUX)
#  include <cerrno>
#  include <csignal>
#  include <ctime>
#  include <cstdio>
#  include <cstdlib>
#  include <execinfo.h>
#  include <fcntl.h>
#  include <link.h>
#  include <poll.h>
#  include <sys/eventfd.h>
#  include <sys/syscall.h>
#  include <sys/uio.h>
#  include <ucontext.h>
#  include <unistd.h>
#elif defined(Q_OS_MACOS)
#  include <mach-o/dyld.h>
#  include <mach-o/loader.h>
#  include <mach/mach.h>
#  include <mach/mach_vm.h>
#  include <sys/ucontext.h>
#elif defined(Q_OS_WIN)
#  include <qt_windows.h>
#  include <intrin.h>
// After windows.h.
#  include <dbghelp.h>
#  include <tlhelp32.h>
#endif

// Code that runs while the target is suspended, or in the signal handler, must not be
// instrumented: under TSan an instrumented access while the target is suspended inside
// TSan's runtime deadlocks (design 0016, the spike).
#if defined(__clang__) || defined(__GNUC__)
#  define SONDE_NOT_INSTRUMENTED __attribute__((no_sanitize("address", "thread", "undefined")))
#else
#  define SONDE_NOT_INSTRUMENTED
#endif

namespace Sonde::Detail {

namespace {

/// @brief @p value as "0x..." in lower case.
QString hex(quintptr value)
{
    return QStringLiteral("0x") + QString::number(value, 16);
}

/// @brief The address to look up for frame @p index: a return address points after its
///        call, so the call is in the byte before it. Frame 0 is where the thread was.
quintptr lookupAddress(const RawStack &stack, int index)
{
    const quintptr pc = stack.pcs.at(static_cast<std::size_t>(index));
    return index == 0 ? pc : pc - 1;
}

/// @brief @p out without the frames above the one at @p below, if that is among the first few;
///        what is then on top is a return address, and is made to point into its call, as the
///        first frame of a stack is looked up as it is.
void startAt([[maybe_unused]] quintptr below, RawStack &out)
{
    constexpr int kMostOfSonde = 16;
    quintptr *const stack = out.pcs.data();
    quintptr *const last = std::next(stack, qMin(out.count, kMostOfSonde));
    if (quintptr *const caller = std::find(stack, last, below); caller != last) {
        std::rotate(stack, caller, std::next(stack, out.count));
        out.count -= static_cast<int>(std::distance(stack, caller));
    }
    if (out.count > 0)
        --out.pcs.front();
}

} // namespace

// The platform code below reads stacks, registers and loaded images by address, and shares
// state with a signal handler: these checks don't fit it.
// NOLINTBEGIN(performance-no-int-to-ptr, cppcoreguidelines-pro-type-reinterpret-cast, cppcoreguidelines-pro-bounds-pointer-arithmetic, cppcoreguidelines-pro-bounds-avoid-unchecked-container-access, cppcoreguidelines-pro-bounds-constant-array-index, cppcoreguidelines-avoid-non-const-global-variables, cppcoreguidelines-pro-type-union-access, cppcoreguidelines-pro-type-cstyle-cast, cppcoreguidelines-pro-type-vararg, modernize-avoid-c-arrays, cppcoreguidelines-avoid-c-arrays, hicpp-signed-bitwise, bugprone-signed-bitwise, readability-function-cognitive-complexity)
// ---------------------------------------------------------------------------------------
#if defined(Q_OS_LINUX)
// A signal to the target. On x86_64 and aarch64 the handler copies the registers and the
// stack, and the sampler unwinds the copy once the thread runs again, with the unwind
// tables (design 0093): the handler calls no unwinder, which can deadlock or crash when it
// interrupts code registering frames, as Mesa's llvmpipe does. Elsewhere, or where the
// copy can't be made, the handler records the stack with backtrace(), which isn't
// async-signal-safe (design 0090). Either way every wait for the handler is bounded, and a
// handler that never finishes turns sampling off rather than hanging the sampler.

namespace {

/// @brief Where a request stands; the handler and the sampler agree through it.
enum RequestState : quint64 {
    Idle, ///< Nothing asked.
    Requested, ///< The signal is sent; the handler on the thread asked for may claim it.
    Writing, ///< The handler is writing the sample.
    Done, ///< The sample is ready.
};

/// @brief The frames backtrace() records above the interrupted code: the handler, and
///        the kernel's return trampoline.
constexpr int kHandlerFrames = 2;

/// @brief How long the sampler waits, after its timeout, for a handler that has claimed
///        the request just in time. One that takes longer is stuck (design 0090).
constexpr std::chrono::milliseconds kHandlerGrace{ 100 };

/// @brief A request as one word, so the handler checks the thread and claims the request
///        in one step: the state in the low byte, the thread's id above it (design 0090).
constexpr quint64 request(RequestState state, pid_t tid)
{
    return (static_cast<quint64>(static_cast<quint32>(tid)) << 8) | state;
}

std::atomic<quint64> g_request{ Idle }; // NOLINT: shared with the signal handler
static_assert(std::atomic<quint64>::is_always_lock_free, "the signal handler needs it");
RawStack g_buffer; // NOLINT: written only by the handler, read after Done
int g_eventFd = -1; // NOLINT: written by the handler when the sample is ready
pthread_t g_target; // NOLINT: the thread signalled
pid_t g_targetTid = 0; // NOLINT: its id
int g_signal = 0; // NOLINT: the signal used, once installed
std::atomic<bool> g_fellBack{ false }; // NOLINT: SIGURG was taken, SIGRTMIN + 3 is used
std::atomic<bool> g_targetSet{ false }; // NOLINT: a thread is the target
std::atomic<bool> g_stopped{ false }; // NOLINT: a handler never finished; sampling is off
std::atomic<bool> g_holdForTest{ false }; // NOLINT: tests keep the handler waiting
std::atomic<bool> g_skipMaskCheck{ false }; // NOLINT: tests signal a thread that blocks it
std::atomic<pid_t> g_lastAnswered{ 0 }; // NOLINT: the thread that answered the last request

#  if defined(SONDE_EH_UNWIND)
/// @brief The most of a stack the handler copies (design 0093, as on Windows).
constexpr std::size_t kStackCopyBytes = std::size_t{ 1 } << 20;
std::array<unsigned char, kStackCopyBytes> g_stackCopy; // NOLINT: written by the handler
EhUnwind::Registers g_registers; // NOLINT: written by the handler
quintptr g_stackAddress = 0; // NOLINT: where the copy starts in the thread's stack
std::size_t g_stackSize = 0; // NOLINT: how much was copied
bool g_copyStacks = false; // NOLINT: the handler copies, rather than call backtrace()

/// @brief Copies the interrupted registers from the handler's @p context into @p out.
SONDE_NOT_INSTRUMENTED void copyRegisters(const void *context, EhUnwind::Registers &out)
{
    const auto *uc = static_cast<const ucontext_t *>(context);
#    if defined(Q_PROCESSOR_X86_64)
    // By DWARF number: rax, rdx, rcx, rbx, rsi, rdi, rbp, rsp, r8-r15, then the return
    // address column, which holds rip.
    static constexpr std::array<int, EhUnwind::kRegisters> kOrder = {
        REG_RAX, REG_RDX, REG_RCX, REG_RBX, REG_RSI, REG_RDI, REG_RBP, REG_RSP, REG_R8,
        REG_R9,  REG_R10, REG_R11, REG_R12, REG_R13, REG_R14, REG_R15, REG_RIP,
    };
    for (std::size_t i = 0; i < kOrder.size(); ++i)
        out.values[i] = static_cast<quintptr>(uc->uc_mcontext.gregs[kOrder[i]]);
    out.pc = static_cast<quintptr>(uc->uc_mcontext.gregs[REG_RIP]);
#    else
    for (std::size_t i = 0; i < 31; ++i)
        out.values[i] = uc->uc_mcontext.regs[i];
    out.values[EhUnwind::kStackPointer] = uc->uc_mcontext.sp;
    out.pc = uc->uc_mcontext.pc;
#    endif
}

/// @brief Whether the handler's @p context is a copy, made when the signal arrived, rather
///        than the one the kernel put on the stack it runs on. ThreadSanitizer keeps a
///        signal for a thread that isn't blocked until that thread's next call into it, and
///        then passes a copy of the registers from when it arrived: by then the thread has
///        moved on, and its stack no longer matches them.
SONDE_NOT_INSTRUMENTED bool contextIsACopy(const void *context)
{
    // The kernel's is beside the handler's frame, on the thread's stack or its
    // alternate one; a copy is in the runtime's own memory.
    constexpr quintptr kNear = quintptr{ 64 } * 1024;
    const auto here = reinterpret_cast<quintptr>(__builtin_frame_address(0));
    const auto at = reinterpret_cast<quintptr>(context);
    return (at > here ? at - here : here - at) > kNear;
}

/// @brief Copies the stack from the interrupted stack pointer up, at most kStackCopyBytes,
///        stopping at the first page that can't be read. A system call: it can't fault.
///        Its constants are of the arguments' own type: syscall() is variadic, and clang
///        leaves half of an int passed on the stack, as x86-64's sixth is, unset.
SONDE_NOT_INSTRUMENTED void copyStack()
{
    const quintptr sp = g_registers.values[EhUnwind::kStackPointer];
    iovec local = { g_stackCopy.data(), g_stackCopy.size() };
    iovec remote = { reinterpret_cast<void *>(sp), g_stackCopy.size() };
    const long copied = syscall(SYS_process_vm_readv, getpid(), &local, 1UL, &remote, 1UL, 0UL);
    g_stackAddress = sp;
    g_stackSize = copied > 0 ? static_cast<std::size_t>(copied) : 0;
}

/// @brief Whether the handler can copy stacks: process_vm_readv() on the process itself
///        works (a seccomp filter may forbid it, as some sandboxes do).
bool canCopyStacks()
{
    std::array<unsigned char, 64> source{ 1 };
    std::array<unsigned char, 64> target{ };
    iovec local = { target.data(), target.size() };
    iovec remote = { source.data(), source.size() };
    return syscall(SYS_process_vm_readv, getpid(), &local, 1UL, &remote, 1UL, 0UL)
            == static_cast<long>(target.size())
            && target[0] == 1;
}
#  endif

/// @brief Why there are no samples once a handler has been stuck.
QString stoppedReason()
{
    return QStringLiteral("stack samples are off: a sampled thread stopped inside Sonde's "
                          "signal handler, and they stay off until the application restarts");
}

/// @brief The calling thread's id. Async-signal-safe.
SONDE_NOT_INSTRUMENTED pid_t currentTid()
{
    return static_cast<pid_t>(syscall(SYS_gettid));
}

/// @brief The signal handler: claims the request if it is for this thread, records the
///        stack, and says so on the eventfd.
// NOLINTNEXTLINE(misc-const-correctness): sa_sigaction's type
SONDE_NOT_INSTRUMENTED void onSampleSignal(int /*signal*/, siginfo_t * /*info*/, void *context)
{
    // A signal that came late, for a request already given up, finds the word Idle or
    // asking another thread, and is ignored (designs 0061, 0090).
    const pid_t tid = currentTid();
    quint64 expected = request(Requested, tid);
    if (!g_request.compare_exchange_strong(expected, request(Writing, tid)))
        return;
    const int savedErrno = errno;
    while (g_holdForTest.load()) {
        const timespec pause = { 0, 1000000 };
        nanosleep(&pause, nullptr);
    }
#  if defined(SONDE_EH_UNWIND)
    if (g_copyStacks) {
        // With a copy, the sample starts here instead, in this handler, and goes up
        // through the runtime that called it to the thread's own frames: the registers and
        // the stack are then of the same moment.
        ucontext_t own;
        if (contextIsACopy(context) && getcontext(&own) == 0) {
            copyRegisters(&own, g_registers);
        } else {
            copyRegisters(context, g_registers);
        }
        copyStack();
        g_request.store(request(Done, tid));
        const quint64 one = 1;
        [[maybe_unused]] const ssize_t written = write(g_eventFd, &one, sizeof one);
        errno = savedErrno;
        return;
    }
#  else
    Q_UNUSED(context)
#  endif
    std::array<void *, RawStack::kCapacity + kHandlerFrames> frames{ };
    const int n = backtrace(frames.data(), static_cast<int>(frames.size()));
    g_buffer.count = 0;
    g_buffer.linkRegisterIndex = -1;
    for (int i = kHandlerFrames; i < n; ++i) {
        g_buffer.pcs[static_cast<std::size_t>(g_buffer.count++)] =
                reinterpret_cast<quintptr>(frames[static_cast<std::size_t>(i)]);
    }
    g_request.store(request(Done, tid));
    const quint64 one = 1;
    [[maybe_unused]] const ssize_t written = write(g_eventFd, &one, sizeof one);
    errno = savedErrno;
}

/// @brief The signal SONDE_STACK_SAMPLES_SIGNAL names, or 0.
int signalFromEnvironment()
{
    bool ok = false;
    const int fromEnv = qEnvironmentVariableIntValue("SONDE_STACK_SAMPLES_SIGNAL", &ok);
    return ok && fromEnv > 0 ? fromEnv : 0;
}

/// @brief Whether the application has a handler of its own on @p sig, in @p handled.
///        Returns why the signal can't be read, or an empty string.
QString applicationHandles(int sig, bool *handled)
{
    struct sigaction current = { };
    if (sigaction(sig, nullptr, &current) != 0)
        return QStringLiteral("signal %1 can't be used").arg(sig);
    *handled = (current.sa_flags & SA_SIGINFO) != 0 ? current.sa_sigaction != nullptr
                                                    : current.sa_handler != SIG_DFL;
    return { };
}

/// @brief The signal to sample with (design 0135): SONDE_STACK_SAMPLES_SIGNAL if set, else
///        SIGURG, which debuggers pass through, else SIGRTMIN + 3. Sets @p sig, and
///        @p fellBack when SIGURG was taken. Returns why none can be used, or an empty string.
QString chooseSignal(int *sig, bool *fellBack)
{
    *fellBack = false;
    bool handled = false;
    if (const int fromEnv = signalFromEnvironment(); fromEnv > 0) {
        if (QString err = applicationHandles(fromEnv, &handled); !err.isEmpty())
            return err;
        if (handled) {
            return QStringLiteral("the application already handles signal %1; set "
                                  "SONDE_STACK_SAMPLES_SIGNAL to a free one")
                    .arg(fromEnv);
        }
        *sig = fromEnv;
        return { };
    }
    if (QString err = applicationHandles(SIGURG, &handled); !err.isEmpty())
        return err;
    if (!handled) {
        *sig = SIGURG;
        return { };
    }
    const int fallback = SIGRTMIN + 3;
    if (QString err = applicationHandles(fallback, &handled); !err.isEmpty())
        return err;
    if (handled) {
        return QStringLiteral("the application already handles SIGURG and signal %1; set "
                              "SONDE_STACK_SAMPLES_SIGNAL to a free one")
                .arg(fallback);
    }
    *sig = fallback;
    *fellBack = true;
    return { };
}

/// @brief Empties the eventfd of anything a handler wrote for an earlier request.
void drainEventFd()
{
    quint64 value = 0;
    while (read(g_eventFd, &value, sizeof value) == sizeof value) { }
}

/// @brief Waits at most @p timeout for a handler to say its sample is ready. poll()'s
///        timeout is relative and monotonic: a step of the wall clock changes nothing.
bool waitForHandler(std::chrono::milliseconds timeout)
{
    using Clock = std::chrono::steady_clock;
    const Clock::time_point end = Clock::now() + timeout;
    for (;;) {
        const auto left = std::max(std::chrono::ceil<std::chrono::milliseconds>(end - Clock::now()),
                                   std::chrono::milliseconds(0));
        pollfd fd = { g_eventFd, POLLIN, 0 };
        const int rc = poll(&fd, 1, static_cast<int>(left.count()));
        if (rc > 0) {
            quint64 value = 0;
            if (read(g_eventFd, &value, sizeof value) == sizeof value)
                return true;
        } else if (rc == 0 || errno != EINTR) {
            return false;
        }
    }
}

} // namespace

QString StackCapture::prepare()
{
    if (g_stopped.load())
        return stoppedReason();
    if (g_targetSet.load())
        return QStringLiteral("another thread's stalls are already being sampled");
    if (g_signal == 0) {
        int sig = 0;
        bool fellBack = false;
        if (QString why = chooseSignal(&sig, &fellBack); !why.isEmpty())
            return why;
        if (g_eventFd < 0) {
            g_eventFd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
            if (g_eventFd < 0)
                return QStringLiteral("no eventfd (%1)").arg(qt_error_string(errno));
        }
#  if defined(SONDE_EH_UNWIND)
        g_copyStacks = canCopyStacks();
#  endif
        // backtrace() loads libgcc_s and allocates on its first call: do that here, never
        // in the handler, which may call it.
        std::array<void *, 4> warm{ };
        backtrace(warm.data(), static_cast<int>(warm.size()));
        struct sigaction sa = { };
        sa.sa_sigaction = onSampleSignal;
        sa.sa_flags = SA_SIGINFO | SA_RESTART;
        sigemptyset(&sa.sa_mask);
        if (sigaction(sig, &sa, nullptr) != 0)
            return QStringLiteral("signal %1 can't be used").arg(sig);
        // The handler stays installed: a signal still on its way after release() must
        // not meet the default action, which for a real-time signal ends the process.
        g_signal = sig;
        g_fellBack.store(fellBack);
        if (fellBack) {
            qWarning("Sonde: %s", qPrintable(StackCapture::signalNote()));
        }
    } else {
        // Installed before: check the application hasn't replaced it since.
        struct sigaction current = { };
        if (sigaction(g_signal, nullptr, &current) != 0 || (current.sa_flags & SA_SIGINFO) == 0
            || current.sa_sigaction != onSampleSignal) {
            return QStringLiteral("the application replaced Sonde's handler for signal %1")
                    .arg(g_signal);
        }
    }
    g_target = pthread_self();
    g_targetTid = currentTid();
    g_targetSet.store(true);
    return { };
}

void StackCapture::release()
{
    g_targetSet.store(false);
}

int StackCapture::signalNumber()
{
    return g_signal;
}

QString StackCapture::signalNote()
{
    if (!g_fellBack.load())
        return { };
    return QStringLiteral("the application handles SIGURG, so stack samples use signal %1, "
                          "which a debugger such as gdb stops on")
            .arg(g_signal);
}

namespace {

/// @brief Asks thread @p tid for a sample with @p send (which sends it the signal), and waits
///        for it at most @p timeout. Returns why there is none, or an empty string.
template <typename Send>
QString requestSample(pid_t tid, Send send, RawStack &out, std::chrono::milliseconds timeout)
{
    if (g_stopped.load())
        return stoppedReason();
    drainEventFd();
    g_request.store(request(Requested, tid));
    if (const int err = send()) {
        g_request.store(Idle);
        return QStringLiteral("the signal couldn't be sent (%1)").arg(qt_error_string(err));
    }
    if (!waitForHandler(timeout)) {
        quint64 expected = request(Requested, tid);
        if (g_request.compare_exchange_strong(expected, Idle))
            return QStringLiteral("it didn't take the signal in time");
        // The handler claimed it just in time: it finishes quickly, or never.
        if (!waitForHandler(kHandlerGrace)) {
            // Its buffer and the word stay the stuck handler's: nothing is sampled again.
            g_stopped.store(true);
            return QStringLiteral("the thread stopped inside Sonde's signal handler; stack "
                                  "samples are off until the application restarts");
        }
    }
    if (g_request.load() != request(Done, tid)) {
        g_request.store(Idle);
        return QStringLiteral("the stack couldn't be read");
    }
#  if defined(SONDE_EH_UNWIND)
    if (g_copyStacks) {
        // The copy stays the sampler's until the word is Idle: no handler writes it.
        EhUnwind::unwind(g_registers, { g_stackAddress, g_stackCopy.data(), g_stackSize }, out);
    } else {
        out = g_buffer;
    }
#  else
    out = g_buffer;
#  endif
    g_request.store(Idle);
    g_lastAnswered.store(tid);
    return out.count > 0 ? QString() : QStringLiteral("the stack couldn't be read");
}

} // namespace

QString StackCapture::capture(RawStack &out, std::chrono::milliseconds timeout)
{
    if (!g_targetSet.load())
        return QStringLiteral("no thread to sample");
    return requestSample(
            g_targetTid, [] { return pthread_kill(g_target, g_signal); }, out, timeout);
}

QList<StackCapture::OtherThread> StackCapture::otherThreads(int limit)
{
    QList<OtherThread> out;
    const pid_t self = currentTid();
    const QStringList tids =
            QDir(QStringLiteral("/proc/self/task")).entryList(QDir::Dirs | QDir::NoDotAndDotDot);
    for (const QString &entry : tids) {
        bool ok = false;
        const auto tid = static_cast<pid_t>(entry.toInt(&ok));
        if (!ok || tid == self || (g_targetSet.load() && tid == g_targetTid))
            continue;
        if (out.size() >= limit)
            break;
        QFile comm(QStringLiteral("/proc/self/task/%1/comm").arg(tid));
        QString name;
        if (comm.open(QIODevice::ReadOnly))
            name = QString::fromUtf8(comm.readAll()).trimmed();
        out.append({ static_cast<quint64>(tid), name, 0 });
    }
    return out;
}

namespace {

/// @brief Whether thread @p tid of this process blocks signal @p sig, from the SigBlk line of
///        /proc/self/task/<tid>/status (design 0173). False when it can't be read. Allocates
///        nothing.
bool blocksSignal(pid_t tid, int sig)
{
    std::array<char, 64> path{ };
    const int length = std::snprintf(path.data(), path.size(), "/proc/self/task/%d/status",
                                     static_cast<int>(tid));
    if (length <= 0 || static_cast<std::size_t>(length) >= path.size())
        return false;
    const int fd = ::open(path.data(), O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return false;
    std::array<char, 4096> text{ };
    std::size_t size = 0;
    while (size < text.size() - 1) {
        const ssize_t n = ::read(fd, text.data() + size, text.size() - 1 - size);
        if (n <= 0)
            break;
        size += static_cast<std::size_t>(n);
    }
    ::close(fd);
    const char *line = std::strstr(text.data(), "\nSigBlk:");
    if (line == nullptr)
        return false;
    char *end = nullptr;
    const unsigned long long mask = std::strtoull(line + 8, &end, 16);
    if (end == line + 8 || sig < 1 || sig > 64)
        return false;
    return ((mask >> (sig - 1)) & 1ULL) != 0;
}

} // namespace

void StackCapture::skipMaskCheckForTest(bool skip)
{
    g_skipMaskCheck.store(skip);
}

QString StackCapture::captureOther(const OtherThread &thread, RawStack &out,
                                   std::chrono::milliseconds timeout)
{
    if (g_signal == 0)
        return QStringLiteral("sampling isn't set up");
    const auto tid = static_cast<pid_t>(thread.id);
    // A stuck handler has stopped sampling for good: say that first, as its thread blocks the
    // signal while it is in the handler.
    if (g_stopped.load())
        return stoppedReason();
    // A thread that blocks the signal never takes it, as Mesa's don't: say so at once rather
    // than wait out the timeout (design 0173). Not the thread that answered the last request:
    // it may still be leaving the handler, where the kernel blocks the signal.
    if (!g_skipMaskCheck.load() && tid != g_lastAnswered.load() && blocksSignal(tid, g_signal))
        return QStringLiteral("it blocks the signal");
    return requestSample(
            tid, [tid] { return syscall(SYS_tgkill, getpid(), tid, g_signal) == 0 ? 0 : errno; },
            out, timeout);
}

void StackCapture::release(QList<OtherThread> &threads)
{
    threads.clear();
}

QString StackCapture::stopped()
{
    return g_stopped.load() ? stoppedReason() : QString();
}

void StackCapture::holdHandlerForTest(bool hold)
{
    g_holdForTest.store(hold);
}

void StackCapture::resumeSamplingForTest()
{
    // Only once the stuck handler has finished: until then the buffer is its.
    while ((g_request.load() & 0xff) == Writing)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    // It says Done before it writes the eventfd: wait for the write too, which a request
    // made after this would otherwise take for its own sample.
    if ((g_request.load() & 0xff) == Done)
        waitForHandler(std::chrono::seconds(10));
    drainEventFd();
    g_request.store(Idle);
    g_stopped.store(false);
}

namespace {

#  if defined(SONDE_EH_UNWIND)
/// @brief The calling thread's stack into @p out with Sonde's own unwinder, which goes on by
///        the frame pointers through code that has no unwind tables, such as QML's compiled
///        code: from a copy, as reading other functions' frames in place is what
///        AddressSanitizer looks for.
void unwindOwnStack(RawStack &out)
{
    constexpr std::size_t kMostCopied = std::size_t{ 256 } * 1024;
    thread_local std::vector<unsigned char> copy;
    copy.resize(kMostCopied);
    ucontext_t context;
    if (getcontext(&context) != 0)
        return;
    EhUnwind::Registers registers;
    copyRegisters(&context, registers);
    const quintptr sp = registers.values[EhUnwind::kStackPointer];
    iovec local = { copy.data(), copy.size() };
    iovec remote = { reinterpret_cast<void *>(sp), copy.size() };
    const long copied = syscall(SYS_process_vm_readv, getpid(), &local, 1UL, &remote, 1UL, 0UL);
    if (copied <= 0)
        return;
    RawStack whole;
    EhUnwind::unwind(registers, { sp, copy.data(), static_cast<std::size_t>(copied) }, whole);
    if (whole.count > out.count)
        out = whole;
}
#  endif

} // namespace

bool StackCapture::here(const void *below, RawStack &out)
{
    std::array<void *, RawStack::kCapacity> frames{ };
    const int n = backtrace(frames.data(), static_cast<int>(frames.size()));
    out.count = 0;
    out.linkRegisterIndex = -1;
    for (int i = 0; i < n; ++i) {
        out.pcs[static_cast<std::size_t>(out.count++)] =
                reinterpret_cast<quintptr>(frames[static_cast<std::size_t>(i)]);
    }
    auto from = reinterpret_cast<quintptr>(below);
#  if defined(SONDE_EH_UNWIND)
    // backtrace() stops at code without unwind tables, which is in no module.
    Dl_info info = { };
    if (out.count > 0 && out.count < RawStack::kCapacity
        && dladdr(reinterpret_cast<void *>(out.pcs[static_cast<std::size_t>(out.count - 1)]), &info)
                == 0) {
        unwindOwnStack(out);
    }
    from = EhUnwind::stripSignature(from);
#  endif
    startAt(from, out);
    return out.count > 0;
}

SONDE_NOT_INSTRUMENTED quintptr StackCapture::crashAddress(const void *context)
{
    const auto *uc = static_cast<const ucontext_t *>(context);
#  if defined(Q_PROCESSOR_X86_64)
    return static_cast<quintptr>(uc->uc_mcontext.gregs[REG_RIP]);
#  else
    return static_cast<quintptr>(uc->uc_mcontext.pc);
#  endif
}

#  if defined(SONDE_EH_UNWIND)
SONDE_NOT_INSTRUMENTED void StackCapture::crashRegisters(const void *context,
                                                         EhUnwind::Registers &out)
{
    copyRegisters(context, out);
}
#  endif

// ---------------------------------------------------------------------------------------
#elif defined(Q_OS_MACOS)
// Suspend the target, read its registers, walk the frame pointers within its stack.

namespace {

mach_port_t g_port = MACH_PORT_NULL; // NOLINT: the target thread
quintptr g_stackLow = 0; // NOLINT: the target's stack bounds
quintptr g_stackHigh = 0; // NOLINT
std::atomic<bool> g_targetSet{ false }; // NOLINT

/// @brief @p p without pointer-authentication bits (arm64e libraries sign return addresses).
SONDE_NOT_INSTRUMENTED inline quintptr stripPac(quintptr p)
{
    return p & 0x0000'7fff'ffff'ffffULL;
}

/// @brief A thread's stack: [low, high).
struct StackBounds
{
    quintptr low = 0; ///< Its lowest address.
    quintptr high = 0; ///< One past its highest.
};

/// @brief Walks the frame records from @p fp into @p out. Reads only within @p stack.
SONDE_NOT_INSTRUMENTED void walkFrames(quintptr fp, StackBounds stack, RawStack &out)
{
    while (out.count < RawStack::kCapacity) {
        if (fp < stack.low || fp + 2 * sizeof(quintptr) > stack.high || fp % sizeof(quintptr))
            break;
        const auto *frame = reinterpret_cast<const quintptr *>(fp);
        const quintptr next = stripPac(frame[0]);
        const quintptr ret = stripPac(frame[1]);
        if (ret == 0)
            break;
        out.pcs[static_cast<std::size_t>(out.count++)] = ret;
        if (next <= fp)
            break;
        fp = next;
    }
}

/// @brief The memory region around @p sp: another thread's stack, found by the kernel, so
///        nothing of the suspended thread's own state (such as a lock it holds) is needed.
SONDE_NOT_INSTRUMENTED StackBounds regionAround(quintptr sp)
{
    mach_vm_address_t address = sp;
    mach_vm_size_t size = 0;
    vm_region_basic_info_data_64_t info = { };
    mach_msg_type_number_t count = VM_REGION_BASIC_INFO_COUNT_64;
    mach_port_t object = MACH_PORT_NULL;
    if (mach_vm_region(mach_task_self(), &address, &size, VM_REGION_BASIC_INFO_64,
                       reinterpret_cast<vm_region_info_t>(&info), &count, &object)
                != KERN_SUCCESS
        || address > sp) {
        return { };
    }
    return { static_cast<quintptr>(address), static_cast<quintptr>(address + size) };
}

/// @brief Suspends thread @p port, copies its stack into @p out, and resumes it. The stack
///        is @p known, or (when that is empty) the region around its stack pointer.
SONDE_NOT_INSTRUMENTED kern_return_t suspendAndWalk(mach_port_t port, StackBounds known,
                                                    RawStack &out)
{
    if (thread_suspend(port) != KERN_SUCCESS)
        return KERN_FAILURE;
    // Between here and thread_resume(): no allocation, no locks, no instrumented code.
    out.count = 0;
    out.linkRegisterIndex = -1;
#  if defined(__arm64__)
    arm_thread_state64_t state = { };
    mach_msg_type_number_t n = ARM_THREAD_STATE64_COUNT;
    const kern_return_t kr = thread_get_state(port, ARM_THREAD_STATE64,
                                              reinterpret_cast<thread_state_t>(&state), &n);
    if (kr == KERN_SUCCESS) {
        const quintptr pc = stripPac(arm_thread_state64_get_pc(state));
        const quintptr fp = stripPac(arm_thread_state64_get_fp(state));
        const quintptr lr = stripPac(arm_thread_state64_get_lr(state));
        const StackBounds stack =
                known.high != 0 ? known : regionAround(stripPac(arm_thread_state64_get_sp(state)));
        out.pcs[static_cast<std::size_t>(out.count++)] = pc;
        // A leaf function may not have saved its caller yet; the caller is then only in
        // lr. FrameNamer drops it if it is in pc's own function (a stale value).
        quintptr firstReturn = 0;
        if (fp >= stack.low && fp + 2 * sizeof(quintptr) <= stack.high)
            firstReturn = stripPac(reinterpret_cast<const quintptr *>(fp)[1]);
        if (lr != 0 && lr != firstReturn) {
            out.linkRegisterIndex = out.count;
            out.pcs[static_cast<std::size_t>(out.count++)] = lr;
        }
        walkFrames(fp, stack, out);
    }
#  else
    x86_thread_state64_t state = { };
    mach_msg_type_number_t n = x86_THREAD_STATE64_COUNT;
    const kern_return_t kr = thread_get_state(port, x86_THREAD_STATE64,
                                              reinterpret_cast<thread_state_t>(&state), &n);
    if (kr == KERN_SUCCESS) {
        const StackBounds stack = known.high != 0 ? known : regionAround(state.__rsp);
        out.pcs[static_cast<std::size_t>(out.count++)] = state.__rip;
        walkFrames(state.__rbp, stack, out);
    }
#  endif
    thread_resume(port);
    return kr;
}

} // namespace

QString StackCapture::prepare()
{
    if (g_targetSet.load())
        return QStringLiteral("another thread's stalls are already being sampled");
    pthread_t self = pthread_self();
    g_port = pthread_mach_thread_np(self);
    g_stackHigh = reinterpret_cast<quintptr>(pthread_get_stackaddr_np(self));
    g_stackLow = g_stackHigh - pthread_get_stacksize_np(self);
    g_targetSet.store(true);
    return { };
}

void StackCapture::release()
{
    g_targetSet.store(false);
}

int StackCapture::signalNumber()
{
    return 0;
}

QString StackCapture::signalNote()
{
    return { };
}

QString StackCapture::capture(RawStack &out, std::chrono::milliseconds /*timeout*/)
{
    if (!g_targetSet.load())
        return QStringLiteral("no thread to sample");
    if (suspendAndWalk(g_port, { g_stackLow, g_stackHigh }, out) != KERN_SUCCESS)
        return QStringLiteral("the thread's registers couldn't be read");
    return out.count > 0 ? QString() : QStringLiteral("the stack couldn't be read");
}

QList<StackCapture::OtherThread> StackCapture::otherThreads(int limit)
{
    QList<OtherThread> out;
    thread_act_array_t list = nullptr;
    mach_msg_type_number_t count = 0;
    if (task_threads(mach_task_self(), &list, &count) != KERN_SUCCESS)
        return out;
    const mach_port_t self = mach_thread_self();
    for (mach_msg_type_number_t i = 0; i < count; ++i) {
        const mach_port_t port = list[i];
        const bool skip =
                port == self || (g_targetSet.load() && port == g_port) || out.size() >= limit;
        thread_identifier_info_data_t id = { };
        mach_msg_type_number_t idCount = THREAD_IDENTIFIER_INFO_COUNT;
        thread_extended_info_data_t ext = { };
        mach_msg_type_number_t extCount = THREAD_EXTENDED_INFO_COUNT;
        if (skip
            || thread_info(port, THREAD_IDENTIFIER_INFO, reinterpret_cast<thread_info_t>(&id),
                           &idCount)
                    != KERN_SUCCESS) {
            mach_port_deallocate(mach_task_self(), port);
            continue;
        }
        QString name;
        if (thread_info(port, THREAD_EXTENDED_INFO, reinterpret_cast<thread_info_t>(&ext),
                        &extCount)
            == KERN_SUCCESS) {
            name = QString::fromUtf8(
                    ext.pth_name,
                    static_cast<qsizetype>(strnlen(ext.pth_name, sizeof ext.pth_name)));
        }
        out.append({ id.thread_id, name, static_cast<quintptr>(port) }); // the port is kept
    }
    mach_port_deallocate(mach_task_self(), self);
    vm_deallocate(mach_task_self(), reinterpret_cast<vm_address_t>(list), count * sizeof(*list));
    return out;
}

QString StackCapture::captureOther(const OtherThread &thread, RawStack &out,
                                   std::chrono::milliseconds /*timeout*/)
{
    if (suspendAndWalk(static_cast<mach_port_t>(thread.handle), { }, out) != KERN_SUCCESS)
        return QStringLiteral("the thread's registers couldn't be read");
    return out.count > 0 ? QString() : QStringLiteral("the stack couldn't be read");
}

void StackCapture::release(QList<OtherThread> &threads)
{
    for (const OtherThread &t : std::as_const(threads))
        mach_port_deallocate(mach_task_self(), static_cast<mach_port_t>(t.handle));
    threads.clear();
}

QString StackCapture::stopped()
{
    return { };
}

void StackCapture::holdHandlerForTest(bool /*hold*/) { }

void StackCapture::resumeSamplingForTest() { }

void StackCapture::skipMaskCheckForTest(bool /*skip*/) { }

SONDE_NOT_INSTRUMENTED bool StackCapture::here(const void *below, RawStack &out)
{
    out.count = 0;
    out.linkRegisterIndex = -1;
    pthread_t self = pthread_self();
    const auto high = reinterpret_cast<quintptr>(pthread_get_stackaddr_np(self));
    walkFrames(reinterpret_cast<quintptr>(__builtin_frame_address(0)),
               { high - pthread_get_stacksize_np(self), high }, out);
    startAt(stripPac(reinterpret_cast<quintptr>(below)), out);
    return out.count > 0;
}

SONDE_NOT_INSTRUMENTED void StackCapture::crashStack(const void *context, RawStack &out)
{
    out.count = 0;
    out.linkRegisterIndex = -1;
    const auto *uc = static_cast<const ucontext_t *>(context);
    pthread_t self = pthread_self();
    const auto high = reinterpret_cast<quintptr>(pthread_get_stackaddr_np(self));
    const StackBounds stack{ high - pthread_get_stacksize_np(self), high };
#  if defined(__arm64__)
    const auto &state = uc->uc_mcontext->__ss;
    const quintptr pc = stripPac(arm_thread_state64_get_pc(state));
    const quintptr fp = stripPac(arm_thread_state64_get_fp(state));
    const quintptr lr = stripPac(arm_thread_state64_get_lr(state));
    out.pcs[static_cast<std::size_t>(out.count++)] = pc;
    // As in a sample: a leaf function's caller may be only in lr.
    quintptr firstReturn = 0;
    if (fp >= stack.low && fp + 2 * sizeof(quintptr) <= stack.high)
        firstReturn = stripPac(reinterpret_cast<const quintptr *>(fp)[1]);
    if (lr != 0 && lr != firstReturn) {
        out.linkRegisterIndex = out.count;
        out.pcs[static_cast<std::size_t>(out.count++)] = lr;
    }
    walkFrames(fp, stack, out);
#  else
    const auto &state = uc->uc_mcontext->__ss;
    out.pcs[static_cast<std::size_t>(out.count++)] = state.__rip;
    walkFrames(state.__rbp, stack, out);
#  endif
}

// ---------------------------------------------------------------------------------------
#elif defined(Q_OS_WIN)
// Suspend the target, read its registers, unwind with the image's unwind tables.

namespace {

HANDLE g_thread = nullptr; // NOLINT: the target thread
ULONG_PTR g_stackLow = 0; // NOLINT: the target's stack bounds
ULONG_PTR g_stackHigh = 0; // NOLINT
std::atomic<bool> g_targetSet{ false }; // NOLINT

} // namespace

QString StackCapture::prepare()
{
#  if defined(_M_X64)
    if (g_targetSet.load())
        return QStringLiteral("another thread's stalls are already being sampled");
    HANDLE handle = nullptr;
    if (!DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &handle,
                         THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION,
                         FALSE, 0)) {
        return QStringLiteral("the thread can't be opened");
    }
    g_thread = handle;
    GetCurrentThreadStackLimits(&g_stackLow, &g_stackHigh);
    g_targetSet.store(true);
    return { };
#  else
    return QStringLiteral("stack samples are only taken on x64 Windows");
#  endif
}

void StackCapture::release()
{
    if (!g_targetSet.exchange(false))
        return;
    CloseHandle(g_thread);
    g_thread = nullptr;
}

int StackCapture::signalNumber()
{
    return 0;
}

QString StackCapture::signalNote()
{
    return { };
}

namespace {

#  if defined(_M_X64)
/// @brief The most of a stack copied per sample: the default stack size (design 0090).
constexpr std::size_t kStackCopy = 1024 * 1024;
/// @brief Room after the copy, so that unwinding a frame cut off at its end reads this
///        buffer rather than past it; a sample stops before a frame that might.
constexpr std::size_t kCopySlack = 64 * 1024;

/// @brief Unwinds a stack copied to @p copy (@p size bytes, from @p original, the
///        stack pointer of @p ctx) into @p out. @p whole: the copy reaches the stack's top.
///        Runs while every thread runs: the unwinder's locks are never held by a thread
///        the sampler has stopped. Changes @p ctx (by reference: CONTEXT is 16-byte
///        aligned, which MSVC can't pass by value).
void unwindCopy(CONTEXT &ctx, DWORD64 original, const std::byte *copy, std::size_t size, bool whole,
                RawStack &out)
{
    const auto base = reinterpret_cast<DWORD64>(copy);
    // A frame further than this from the end may have been cut off: stop before it.
    const DWORD64 end = base + (whole || size < kCopySlack ? size : size - kCopySlack);
    // Registers that point into the stack (the stack pointer, a frame pointer, and those
    // restored from it) are moved into the copy, so the unwinder reads the copy.
    const auto intoCopy = [&ctx, original, size, base] {
        for (DWORD64 *r : { &ctx.Rsp, &ctx.Rbp, &ctx.Rbx, &ctx.Rsi, &ctx.Rdi, &ctx.R12, &ctx.R13,
                            &ctx.R14, &ctx.R15 }) {
            if (*r >= original && *r < original + size)
                *r = *r - original + base;
        }
    };
    intoCopy();
    while (out.count < RawStack::kCapacity && ctx.Rip != 0 && ctx.Rsp >= base && ctx.Rsp < end) {
        out.pcs[static_cast<std::size_t>(out.count++)] = ctx.Rip;
        // Held while its unwind tables are read: it can't be unloaded meanwhile.
        HMODULE module = nullptr;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                           reinterpret_cast<LPCWSTR>(ctx.Rip), &module);
        DWORD64 imageBase = 0;
        PRUNTIME_FUNCTION fn = RtlLookupFunctionEntry(ctx.Rip, &imageBase, nullptr);
        bool more = true;
        if (fn == nullptr) {
            // A leaf function: its return address is on top of the stack.
            if (ctx.Rsp + sizeof(DWORD64) > base + size) {
                more = false;
            } else {
                std::memcpy(&ctx.Rip, reinterpret_cast<const void *>(ctx.Rsp), sizeof(DWORD64));
                ctx.Rsp += sizeof(DWORD64);
            }
        } else {
            void *handlerData = nullptr;
            DWORD64 establisher = 0;
            RtlVirtualUnwind(UNW_FLAG_NHANDLER, imageBase, ctx.Rip, fn, &ctx, &handlerData,
                             &establisher, nullptr);
        }
        if (module != nullptr)
            FreeLibrary(module);
        if (!more)
            break;
        intoCopy();
    }
}

/// @brief Suspends @p thread, copies its registers and stack, resumes it, and unwinds the
///        copy into @p out (design 0090). The stack is [@p low, @p high), or (when
///        @p high is 0) the memory region around its stack pointer, which the kernel
///        gives without anything of the thread's own state.
QString suspendAndUnwind(HANDLE thread, ULONG_PTR low, ULONG_PTR high, RawStack &out)
{
    // Allocated before the thread stops: only the sampler's thread uses it.
    thread_local std::vector<std::byte> copy;
    copy.resize(kStackCopy + kCopySlack);
    out.count = 0;
    out.linkRegisterIndex = -1;
    if (SuspendThread(thread) == static_cast<DWORD>(-1))
        return QStringLiteral("the thread couldn't be suspended");
    // Between here and ResumeThread(): no allocation, no locks, no unwinding.
    CONTEXT ctx = { };
    ctx.ContextFlags = CONTEXT_FULL;
    // GetThreadContext also waits until the suspension has taken effect.
    const bool ok = GetThreadContext(thread, &ctx) != 0;
    if (ok && high == 0) {
        MEMORY_BASIC_INFORMATION region = { };
        if (VirtualQuery(reinterpret_cast<LPCVOID>(ctx.Rsp), &region, sizeof region) != 0) {
            low = reinterpret_cast<ULONG_PTR>(region.BaseAddress);
            high = low + region.RegionSize;
        }
    }
    std::size_t copied = 0;
    if (ok && ctx.Rsp >= low && ctx.Rsp < high) {
        copied = std::min<std::size_t>(high - ctx.Rsp, kStackCopy);
        std::memcpy(copy.data(), reinterpret_cast<const void *>(ctx.Rsp), copied);
    }
    ResumeThread(thread);
    if (!ok)
        return QStringLiteral("the thread's registers couldn't be read");
    unwindCopy(ctx, ctx.Rsp, copy.data(), copied, copied == high - ctx.Rsp, out);
    return out.count > 0 ? QString() : QStringLiteral("the stack couldn't be read");
}
#  endif

} // namespace

QString StackCapture::capture(RawStack &out, std::chrono::milliseconds /*timeout*/)
{
#  if defined(_M_X64)
    if (!g_targetSet.load())
        return QStringLiteral("no thread to sample");
    return suspendAndUnwind(g_thread, g_stackLow, g_stackHigh, out);
#  else
    Q_UNUSED(out);
    return QStringLiteral("stack samples are only taken on x64 Windows");
#  endif
}

QList<StackCapture::OtherThread> StackCapture::otherThreads(int limit)
{
    QList<OtherThread> out;
#  if defined(_M_X64)
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snapshot == INVALID_HANDLE_VALUE)
        return out;
    const DWORD process = GetCurrentProcessId();
    const DWORD self = GetCurrentThreadId();
    const DWORD target = g_targetSet.load() ? GetThreadId(g_thread) : 0;
    THREADENTRY32 entry = { };
    entry.dwSize = sizeof entry;
    for (BOOL more = Thread32First(snapshot, &entry); more && out.size() < limit;
         more = Thread32Next(snapshot, &entry)) {
        if (entry.th32OwnerProcessID != process || entry.th32ThreadID == self
            || entry.th32ThreadID == target) {
            continue;
        }
        HANDLE thread = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT
                                           | THREAD_QUERY_LIMITED_INFORMATION,
                                   FALSE, entry.th32ThreadID);
        if (thread == nullptr)
            continue;
        QString name;
        PWSTR description = nullptr;
        if (SUCCEEDED(GetThreadDescription(thread, &description)) && description != nullptr) {
            name = QString::fromWCharArray(description);
            LocalFree(description);
        }
        out.append({ entry.th32ThreadID, name, reinterpret_cast<quintptr>(thread) });
    }
    CloseHandle(snapshot);
#  else
    Q_UNUSED(limit);
#  endif
    return out;
}

QString StackCapture::captureOther(const OtherThread &thread, RawStack &out,
                                   std::chrono::milliseconds /*timeout*/)
{
#  if defined(_M_X64)
    return suspendAndUnwind(reinterpret_cast<HANDLE>(thread.handle), 0, 0, out);
#  else
    Q_UNUSED(thread);
    Q_UNUSED(out);
    return QStringLiteral("stack samples are only taken on x64 Windows");
#  endif
}

void StackCapture::release(QList<OtherThread> &threads)
{
    for (const OtherThread &t : std::as_const(threads)) {
        if (t.handle != 0)
            CloseHandle(reinterpret_cast<HANDLE>(t.handle));
    }
    threads.clear();
}

QString StackCapture::stopped()
{
    return { };
}

bool StackCapture::here(const void *below, RawStack &out)
{
    out.count = 0;
    out.linkRegisterIndex = -1;
#  if defined(_M_X64)
    // Not CaptureStackBackTrace(): it stops at code made at run time, such as QML's.
    ULONG_PTR low = 0;
    ULONG_PTR high = 0;
    GetCurrentThreadStackLimits(&low, &high);
    CONTEXT ctx = { };
    RtlCaptureContext(&ctx);
    while (out.count < RawStack::kCapacity && ctx.Rip != 0 && ctx.Rsp >= low && ctx.Rsp < high) {
        out.pcs[static_cast<std::size_t>(out.count++)] = ctx.Rip;
        low = ctx.Rsp + 1; // a caller's frame is always higher up
        DWORD64 imageBase = 0;
        if (PRUNTIME_FUNCTION fn = RtlLookupFunctionEntry(ctx.Rip, &imageBase, nullptr)) {
            void *handlerData = nullptr;
            DWORD64 establisher = 0;
            RtlVirtualUnwind(UNW_FLAG_NHANDLER, imageBase, ctx.Rip, fn, &ctx, &handlerData,
                             &establisher, nullptr);
            continue;
        }
        // A function that made a call and has no tables: Qt's JIT keeps frame pointers.
        const DWORD64 frame = ctx.Rbp;
        if (frame < ctx.Rsp || frame % sizeof(DWORD64) != 0 || frame + 2 * sizeof(DWORD64) > high)
            break;
        const auto *record = reinterpret_cast<const DWORD64 *>(frame);
        ctx.Rbp = record[0];
        ctx.Rip = record[1];
        ctx.Rsp = frame + 2 * sizeof(DWORD64);
    }
#  else
    std::array<void *, RawStack::kCapacity> frames{ };
    const USHORT n =
            CaptureStackBackTrace(0, static_cast<DWORD>(frames.size()), frames.data(), nullptr);
    for (USHORT i = 0; i < n; ++i)
        out.pcs[static_cast<std::size_t>(out.count++)] = reinterpret_cast<quintptr>(frames[i]);
#  endif
    startAt(reinterpret_cast<quintptr>(below), out);
    return out.count > 0;
}

void StackCapture::holdHandlerForTest(bool /*hold*/) { }

void StackCapture::resumeSamplingForTest() { }

void StackCapture::skipMaskCheckForTest(bool /*skip*/) { }

// ---------------------------------------------------------------------------------------
#else

bool StackCapture::here(const void * /*below*/, RawStack &out)
{
    out.count = 0;
    return false;
}

QString StackCapture::prepare()
{
    return QStringLiteral("stack samples aren't supported on this platform");
}

void StackCapture::release() { }

int StackCapture::signalNumber()
{
    return 0;
}

QString StackCapture::signalNote()
{
    return { };
}

QString StackCapture::capture(RawStack &, std::chrono::milliseconds)
{
    return QStringLiteral("stack samples aren't supported on this platform");
}

QList<StackCapture::OtherThread> StackCapture::otherThreads(int)
{
    return { };
}

QString StackCapture::captureOther(const OtherThread &, RawStack &, std::chrono::milliseconds)
{
    return QStringLiteral("stack samples aren't supported on this platform");
}

void StackCapture::release(QList<OtherThread> &threads)
{
    threads.clear();
}

QString StackCapture::stopped()
{
    return { };
}

void StackCapture::holdHandlerForTest(bool /*hold*/) { }

void StackCapture::resumeSamplingForTest() { }

void StackCapture::skipMaskCheckForTest(bool /*skip*/) { }

#endif
// NOLINTEND(performance-no-int-to-ptr, cppcoreguidelines-pro-type-reinterpret-cast, cppcoreguidelines-pro-bounds-pointer-arithmetic, cppcoreguidelines-pro-bounds-avoid-unchecked-container-access, cppcoreguidelines-pro-bounds-constant-array-index, cppcoreguidelines-avoid-non-const-global-variables, cppcoreguidelines-pro-type-union-access, cppcoreguidelines-pro-type-cstyle-cast, cppcoreguidelines-pro-type-vararg, modernize-avoid-c-arrays, cppcoreguidelines-avoid-c-arrays, hicpp-signed-bitwise, bugprone-signed-bitwise, readability-function-cognitive-complexity)

// ---------------------------------------------------------------------------------------
// Names: only from sources that can't be wrong (design 0016); otherwise module and offset.

namespace {

/// @brief What is known about the module that contains an address.
struct ModuleFacts
{
    quintptr base = 0; ///< Load address.
    QString path; ///< File.
    QString buildId; ///< ELF build ID, Mach-O UUID, or PDB signature and age; may be empty.
};

/// @brief A frame's certain name, and its source file and line when known.
struct FrameFacts
{
    QString name; ///< Empty unless certain.
    QString file; ///< Empty if not known.
    int line = 0; ///< 0 if not known.
};

// The platform code below reads stacks, registers and loaded images by address, and shares
// state with a signal handler: these checks don't fit it.
// NOLINTBEGIN(performance-no-int-to-ptr, cppcoreguidelines-pro-type-reinterpret-cast, cppcoreguidelines-pro-bounds-pointer-arithmetic, cppcoreguidelines-pro-bounds-avoid-unchecked-container-access, cppcoreguidelines-pro-bounds-constant-array-index, cppcoreguidelines-avoid-non-const-global-variables, cppcoreguidelines-pro-type-union-access, cppcoreguidelines-pro-type-cstyle-cast, cppcoreguidelines-pro-type-vararg, modernize-avoid-c-arrays, cppcoreguidelines-avoid-c-arrays, hicpp-signed-bitwise, bugprone-signed-bitwise, readability-function-cognitive-complexity)
#if defined(Q_OS_LINUX)

/// @brief The GNU build ID of the object loaded at @p base, as hex, or empty.
QString elfBuildId(quintptr base)
{
    struct Search
    {
        quintptr base;
        QString id;
    } search{ base, { } };
    dl_iterate_phdr(
            [](dl_phdr_info *info, size_t, void *data) -> int {
                auto *s = static_cast<Search *>(data);
                // The object's lowest PT_LOAD address is what dladdr() calls its base.
                quintptr low = ~static_cast<quintptr>(0);
                for (int i = 0; i < info->dlpi_phnum; ++i) {
                    if (info->dlpi_phdr[i].p_type == PT_LOAD) {
                        low = qMin(low,
                                   static_cast<quintptr>(info->dlpi_addr
                                                         + info->dlpi_phdr[i].p_vaddr));
                    }
                }
                if (low != s->base)
                    return 0;
                for (int i = 0; i < info->dlpi_phnum; ++i) {
                    const ElfW(Phdr) &ph = info->dlpi_phdr[i];
                    if (ph.p_type != PT_NOTE)
                        continue;
                    const auto *p = reinterpret_cast<const char *>(info->dlpi_addr + ph.p_vaddr);
                    const char *end = p + ph.p_memsz;
                    while (p + sizeof(ElfW(Nhdr)) <= end) {
                        const auto *note = reinterpret_cast<const ElfW(Nhdr) *>(p);
                        const char *name = p + sizeof(ElfW(Nhdr));
                        const char *desc = name + ((note->n_namesz + 3) & ~3U);
                        if (note->n_type == NT_GNU_BUILD_ID && note->n_namesz == 4
                            && std::memcmp(name, "GNU", 4) == 0) {
                            s->id = QString::fromLatin1(
                                    QByteArray(desc, static_cast<int>(note->n_descsz)).toHex());
                            return 1;
                        }
                        p = desc + ((note->n_descsz + 3) & ~3U);
                    }
                }
                return 1;
            },
            &search);
    return search.id;
}

/// @brief A module's file, as ElfSymbols::nameAt() takes it: empty for the program, which the
///        loader knows only by the name it was started by, such as one found through PATH.
QString symbolFile(quintptr base, const char *name)
{
    static const quintptr program = [] {
        quintptr low = ~static_cast<quintptr>(0);
        dl_iterate_phdr(
                [](dl_phdr_info *info, size_t, void *data) -> int {
                    auto *lowest = static_cast<quintptr *>(data);
                    for (int i = 0; i < info->dlpi_phnum; ++i) {
                        const ElfW(Phdr) &ph = info->dlpi_phdr[i];
                        if (ph.p_type == PT_LOAD) {
                            *lowest = qMin(*lowest,
                                           static_cast<quintptr>(info->dlpi_addr + ph.p_vaddr));
                        }
                    }
                    return 1; // the program comes first
                },
                &low);
        return low;
    }();
    return base == program || name == nullptr ? QString() : QString::fromLocal8Bit(name);
}

ModuleFacts moduleFacts(quintptr pc)
{
    Dl_info info = { };
    if (dladdr(reinterpret_cast<void *>(pc), &info) == 0 || info.dli_fbase == nullptr)
        return { };
    ModuleFacts m;
    m.base = reinterpret_cast<quintptr>(info.dli_fbase);
    m.path = info.dli_fname && *info.dli_fname ? QString::fromLocal8Bit(info.dli_fname)
                                               : QCoreApplication::applicationFilePath();
    m.buildId = elfBuildId(m.base);
    return m;
}

FrameFacts frameFacts(quintptr address, bool readTable)
{
    // glibc's dladdr() names a symbol only if the address is within its recorded size,
    // so a name it gives is the right one; it names only exported symbols.
    Dl_info info = { };
    if (dladdr(reinterpret_cast<void *>(address), &info) == 0)
        return { };
    if (info.dli_sname != nullptr)
        return { demangled(info.dli_sname), { }, 0 };
    if (!readTable)
        return { };
    // The others are in the file's own symbol table, unless it is stripped (design 0150).
    const auto base = reinterpret_cast<quintptr>(info.dli_fbase);
    const QByteArray name = ElfSymbols::nameAt(base, symbolFile(base, info.dli_fname), address,
                                               [base] { return elfBuildId(base); });
    return { name.isEmpty() ? QString() : demangled(name.constData()), { }, 0 };
}

} // namespace

ModuleRange moduleRange(quintptr address)
{
    struct Search
    {
        quintptr address = 0;
        ModuleRange range;
    } search{ address, { } };
    dl_iterate_phdr(
            [](dl_phdr_info *info, size_t, void *data) -> int {
                auto *found = static_cast<Search *>(data);
                ModuleRange range{ ~static_cast<quintptr>(0), 0 };
                for (int i = 0; i < info->dlpi_phnum; ++i) {
                    const ElfW(Phdr) &ph = info->dlpi_phdr[i];
                    if (ph.p_type != PT_LOAD)
                        continue;
                    const quintptr low = info->dlpi_addr + ph.p_vaddr;
                    range.low = qMin(range.low, low);
                    range.high = qMax(range.high, low + ph.p_memsz);
                }
                if (!range.contains(found->address))
                    return 0;
                found->range = range;
                return 1;
            },
            &search);
    return search.range;
}

quint64 loadedModulesMark(quintptr /*address*/)
{
    quint64 unloaded = 0;
    dl_iterate_phdr(
            [](dl_phdr_info *info, size_t, void *data) -> int {
                *static_cast<quint64 *>(data) = info->dlpi_subs;
                return 1; // the count is the same in each
            },
            &unloaded);
    return unloaded;
}

QString landmarkName(quintptr /*pc*/)
{
    return { };
}

namespace {

/// @brief The start of the function that contains @p address, or 0 if unknown.
quintptr functionStart(quintptr address)
{
    Dl_info info = { };
    if (dladdr(reinterpret_cast<void *>(address), &info) == 0 || info.dli_sname == nullptr)
        return 0;
    return reinterpret_cast<quintptr>(info.dli_saddr);
}

#elif defined(Q_OS_MACOS)

/// @brief What the load commands of a Mach-O image say, for naming.
struct MachImage
{
    quintptr header = 0; ///< Where the image is loaded.
    quintptr textVmaddr = 0; ///< __TEXT's address in the file.
    quint64 textSize = 0; ///< __TEXT's size: the image's code, from its header on.
    const quint8 *functionStarts = nullptr; ///< LC_FUNCTION_STARTS data, if readable.
    quint32 functionStartsSize = 0; ///< Its size.
    QString uuid; ///< LC_UUID, as hex.
};

MachImage machImage(quintptr header)
{
    MachImage image;
    image.header = header;
    const auto *h = reinterpret_cast<const mach_header_64 *>(header);
    if (h->magic != MH_MAGIC_64)
        return image;
    const auto *cmd = reinterpret_cast<const load_command *>(h + 1);
    const segment_command_64 *linkedit = nullptr;
    const linkedit_data_command *starts = nullptr;
    for (quint32 i = 0; i < h->ncmds; ++i) {
        if (cmd->cmd == LC_SEGMENT_64) {
            const auto *seg = reinterpret_cast<const segment_command_64 *>(cmd);
            if (std::strncmp(seg->segname, SEG_TEXT, sizeof(seg->segname)) == 0) {
                image.textVmaddr = seg->vmaddr;
                image.textSize = seg->vmsize;
            } else if (std::strncmp(seg->segname, SEG_LINKEDIT, sizeof(seg->segname)) == 0) {
                linkedit = seg;
            }
        } else if (cmd->cmd == LC_FUNCTION_STARTS) {
            starts = reinterpret_cast<const linkedit_data_command *>(cmd);
        } else if (cmd->cmd == LC_UUID) {
            const auto *u = reinterpret_cast<const uuid_command *>(cmd);
            image.uuid = QString::fromLatin1(
                    QByteArray(reinterpret_cast<const char *>(u->uuid), sizeof(u->uuid)).toHex());
        }
        cmd = reinterpret_cast<const load_command *>(reinterpret_cast<const char *>(cmd)
                                                     + cmd->cmdsize);
    }
    if (linkedit && starts) {
        const quintptr slide = header - image.textVmaddr;
        const quintptr linkeditStart = slide + linkedit->vmaddr;
        const quintptr data = linkeditStart - linkedit->fileoff + starts->dataoff;
        // Only if it lies within __LINKEDIT as mapped (in the shared cache it may not).
        if (data >= linkeditStart && data + starts->datasize <= linkeditStart + linkedit->vmsize) {
            image.functionStarts = reinterpret_cast<const quint8 *>(data);
            image.functionStartsSize = starts->datasize;
        }
    }
    return image;
}

/// @brief The start of the function in @p image that contains @p address, from
///        LC_FUNCTION_STARTS, or 0 if unknown.
quintptr functionStartIn(const MachImage &image, quintptr address)
{
    if (!image.functionStarts)
        return 0;
    quintptr current = image.header; // the deltas start at __TEXT, where the header is
    quintptr best = 0;
    const quint8 *p = image.functionStarts;
    const quint8 *end = p + image.functionStartsSize;
    while (p < end) {
        quint64 delta = 0;
        int shift = 0;
        quint8 byte = 0;
        do {
            byte = *p++;
            delta |= static_cast<quint64>(byte & 0x7fU) << shift;
            shift += 7;
        } while ((byte & 0x80) && p < end && shift < 64);
        if (delta == 0)
            break;
        current += delta;
        if (current > address)
            break;
        best = current;
    }
    return best;
}

/// @brief The image that contains an address, held loaded while this lives, so that its
///        headers and symbol names can be read (design 0090). Frames are named after the
///        sample was taken, and the image may have been unloaded since.
class HeldImage
{
public:
    explicit HeldImage(quintptr address)
    {
        if (dladdr(reinterpret_cast<void *>(address), &m_info) == 0 || m_info.dli_fbase == nullptr)
            return;
        // The main executable is never unloaded, and dlopen() may not find it by path.
        if (m_info.dli_fbase == _dyld_get_image_header(0)) {
            m_held = true;
            return;
        }
        m_handle = dlopen(m_info.dli_fname, RTLD_LAZY | RTLD_NOLOAD);
        if (m_handle == nullptr)
            return; // unloaded since the sample was taken
        // Held now; the address must still be in the same image.
        const void *base = m_info.dli_fbase;
        m_held =
                dladdr(reinterpret_cast<void *>(address), &m_info) != 0 && m_info.dli_fbase == base;
    }
    ~HeldImage()
    {
        if (m_handle != nullptr)
            dlclose(m_handle);
    }
    HeldImage(const HeldImage &) = delete;
    HeldImage &operator=(const HeldImage &) = delete;
    HeldImage(HeldImage &&) = delete;
    HeldImage &operator=(HeldImage &&) = delete;

    /// @brief Whether the image is held, and info() describes the address.
    bool held() const { return m_held; }
    /// @brief What dladdr() says of the address.
    const Dl_info &info() const { return m_info; }

private:
    Dl_info m_info = { };
    void *m_handle = nullptr;
    bool m_held = false;
};

ModuleFacts moduleFacts(quintptr pc)
{
    const HeldImage image(pc);
    if (!image.held())
        return { };
    ModuleFacts m;
    m.base = reinterpret_cast<quintptr>(image.info().dli_fbase);
    m.path = QString::fromLocal8Bit(image.info().dli_fname);
    m.buildId = machImage(m.base).uuid;
    return m;
}

/// @brief The start of the function that contains @p address, or 0 if unknown.
quintptr functionStart(quintptr address)
{
    const HeldImage image(address);
    if (!image.held())
        return 0;
    return functionStartIn(machImage(reinterpret_cast<quintptr>(image.info().dli_fbase)), address);
}

FrameFacts frameFacts(quintptr address, bool /*readTable*/)
{
    // Mach-O symbols have no size: dladdr() gives the nearest symbol below, which in a
    // stripped image can be another function. The name is certain only if that symbol
    // starts the very function that contains the address.
    const HeldImage image(address);
    if (!image.held() || image.info().dli_sname == nullptr)
        return { };
    const quintptr start = functionStart(address);
    if (start == 0 || start != reinterpret_cast<quintptr>(image.info().dli_saddr))
        return { };
    return { demangled(image.info().dli_sname), { }, 0 };
}

} // namespace

ModuleRange moduleRange(quintptr address)
{
    const HeldImage image(address);
    if (!image.held())
        return { };
    const auto base = reinterpret_cast<quintptr>(image.info().dli_fbase);
    const quint64 size = machImage(base).textSize;
    return size > 0 ? ModuleRange{ base, base + size } : ModuleRange{ };
}

quint64 loadedModulesMark(quintptr /*address*/)
{
    // Asking dyld about an address searches the image's symbols, which takes some hundred
    // microseconds in a debug build. This counts the images that go instead.
    static std::atomic<quint64> unloaded{ 0 };
    static const bool registered = [] {
        _dyld_register_func_for_remove_image(
                [](const mach_header *, intptr_t) { unloaded.fetch_add(1); });
        return true;
    }();
    return registered ? unloaded.load() : 0;
}

QString landmarkName(quintptr /*pc*/)
{
    return { };
}

namespace {

#elif defined(Q_OS_WIN)

/// @brief Sonde's own DbgHelp session, or null (design 0090). Its handle is a duplicate
///        of the process's, so it is apart from any session the application has.
///        Modules are loaded into it as frames need them, under dbgHelpMutex().
HANDLE dbgHelpSession()
{
    static const HANDLE session = []() -> HANDLE {
        HANDLE process = nullptr;
        if (!DuplicateHandle(GetCurrentProcess(), GetCurrentProcess(), GetCurrentProcess(),
                             &process, 0, FALSE, DUPLICATE_SAME_ACCESS)) {
            return nullptr;
        }
        SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS | SYMOPT_LOAD_LINES
                      | SYMOPT_FAIL_CRITICAL_ERRORS);
        if (!SymInitializeW(process, nullptr, FALSE)) {
            CloseHandle(process);
            return nullptr;
        }
        return process;
    }();
    return session;
}

/// @brief Held around every use of the session: DbgHelp is single-threaded, and frames are
///        named on the sampler thread and, for a queued slot's name, on whichever thread
///        delivers it (design 0103; the 1.17.0 review).
std::mutex &dbgHelpMutex()
{
    static std::mutex mutex;
    return mutex;
}

/// @brief The size of the PE image at @p base, from its headers.
DWORD imageSize(quintptr base)
{
    const auto *dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE)
        return 0;
    const auto *nt = reinterpret_cast<const IMAGE_NT_HEADERS *>(base + dos->e_lfanew);
    return nt->OptionalHeader.SizeOfImage;
}

/// @brief Loads @p module (held by the caller) into @p session, once per base and path:
///        a module loaded again at the same base from another file replaces the old one.
bool loadModule(HANDLE session, HMODULE module)
{
    static QHash<quintptr, QString> loaded; // under dbgHelpMutex()
    const auto base = reinterpret_cast<quintptr>(module);
    std::array<wchar_t, MAX_PATH> path{ };
    const DWORD n = GetModuleFileNameW(module, path.data(), static_cast<DWORD>(path.size()));
    const QString name = QString::fromWCharArray(path.data(), static_cast<int>(n));
    if (const auto it = loaded.constFind(base); it != loaded.constEnd()) {
        if (*it == name)
            return true;
        SymUnloadModule64(session, base);
        loaded.erase(it);
    }
    if (SymLoadModuleExW(session, nullptr, path.data(), nullptr, base, imageSize(base), nullptr, 0)
                == 0
        && GetLastError() != ERROR_SUCCESS) {
        return false;
    }
    loaded.insert(base, name);
    return true;
}

/// @brief The CodeView signature (GUID and age) of the PE image at @p base, as hex.
QString pdbSignature(quintptr base)
{
    const auto *dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE)
        return { };
    const auto *nt = reinterpret_cast<const IMAGE_NT_HEADERS *>(base + dos->e_lfanew);
    const IMAGE_DATA_DIRECTORY &dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_DEBUG];
    const auto *entries =
            reinterpret_cast<const IMAGE_DEBUG_DIRECTORY *>(base + dir.VirtualAddress);
    const DWORD n = dir.Size / sizeof(IMAGE_DEBUG_DIRECTORY);
    for (DWORD i = 0; i < n; ++i) {
        if (entries[i].Type != IMAGE_DEBUG_TYPE_CODEVIEW || entries[i].AddressOfRawData == 0)
            continue;
        const auto *cv = reinterpret_cast<const quint8 *>(base + entries[i].AddressOfRawData);
        if (std::memcmp(cv, "RSDS", 4) != 0)
            continue;
        // RSDS, a 16-byte GUID, then a 4-byte age.
        const QByteArray guid(reinterpret_cast<const char *>(cv + 4), 16);
        quint32 age = 0;
        std::memcpy(&age, cv + 20, sizeof(age));
        return QString::fromLatin1(guid.toHex()) + QString::number(age, 16);
    }
    return { };
}

ModuleFacts moduleFacts(quintptr pc)
{
    // A reference, held while its headers are read: it can't be unloaded meanwhile.
    HMODULE module = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, reinterpret_cast<LPCWSTR>(pc),
                            &module)) {
        return { };
    }
    const auto release = qScopeGuard([module] { FreeLibrary(module); });
    ModuleFacts m;
    m.base = reinterpret_cast<quintptr>(module);
    std::array<wchar_t, MAX_PATH> path{ };
    const DWORD n = GetModuleFileNameW(module, path.data(), static_cast<DWORD>(path.size()));
    m.path = QString::fromWCharArray(path.data(), static_cast<int>(n));
    m.buildId = pdbSignature(m.base);
    return m;
}

/// @brief Where the function that contains @p pc starts, or 0: its first part, if the compiler
///        split it.
quintptr functionEntry(quintptr pc)
{
#  if defined(_M_X64)
    DWORD64 base = 0;
    const RUNTIME_FUNCTION *fn = RtlLookupFunctionEntry(pc, &base, nullptr);
    for (int i = 0; fn != nullptr && i < 32; ++i) {
        // UNWIND_INFO: the flags are the high five bits of its first byte; the third byte
        // counts the two-byte codes that follow its four bytes, and then the entry of the
        // part before this one, if there is one.
        const auto *info = reinterpret_cast<const quint8 *>(base + fn->UnwindData);
        if (((info[0] >> 3) & UNW_FLAG_CHAININFO) == 0)
            return base + fn->BeginAddress;
        const int codes = (info[2] + 1) & ~1;
        fn = reinterpret_cast<const RUNTIME_FUNCTION *>(info + 4 + 2 * codes);
    }
#  else
    Q_UNUSED(pc)
#  endif
    return 0;
}

FrameFacts frameFacts(quintptr address, bool readTable)
{
    if (!readTable)
        return { };
    // Without a PDB, DbgHelp gives the nearest exported name, however far away: names
    // are taken only from modules whose PDB is loaded, and only within the symbol.
    const HANDLE process = dbgHelpSession();
    if (process == nullptr)
        return { };
    // Held while DbgHelp reads it: it can't be unloaded meanwhile.
    HMODULE held = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                            reinterpret_cast<LPCWSTR>(address), &held)) {
        return { };
    }
    const auto release = qScopeGuard([held] { FreeLibrary(held); });
    const std::scoped_lock lock(dbgHelpMutex());
    if (!loadModule(process, held))
        return { };
    constexpr int kMaxName = 512;
    std::array<char, sizeof(SYMBOL_INFOW) + kMaxName * sizeof(wchar_t)> buffer{ };
    auto *symbol = reinterpret_cast<SYMBOL_INFOW *>(buffer.data());
    symbol->SizeOfStruct = sizeof(SYMBOL_INFOW);
    symbol->MaxNameLen = kMaxName;
    DWORD64 displacement = 0;
    // Looking the name up first loads the module's symbols: with deferred loading, the
    // module's symbol type says "deferred" until something does.
    if (!SymFromAddrW(process, address, &displacement, symbol)
        || (symbol->Size != 0 && displacement >= symbol->Size)) {
        return { };
    }
    IMAGEHLP_MODULEW64 module = { };
    module.SizeOfStruct = sizeof(module);
    if (!SymGetModuleInfoW64(process, address, &module) || module.SymType != SymPdb)
        return { };
    FrameFacts f;
    f.name = QString::fromWCharArray(symbol->Name, static_cast<int>(symbol->NameLen));
    IMAGEHLP_LINEW64 line = { };
    line.SizeOfStruct = sizeof(line);
    DWORD column = 0;
    if (SymGetLineFromAddrW64(process, address, &column, &line)) {
        f.file = QString::fromWCharArray(line.FileName);
        f.line = static_cast<int>(line.LineNumber);
    }
    return f;
}

quintptr functionStart(quintptr)
{
    return 0;
}

} // namespace

ModuleRange moduleRange(quintptr address)
{
    HMODULE module = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                            reinterpret_cast<LPCWSTR>(address), &module)) {
        return { };
    }
    const auto release = qScopeGuard([module] { FreeLibrary(module); });
    const auto base = reinterpret_cast<quintptr>(module);
    return { base, base + imageSize(base) };
}

quint64 loadedModulesMark(quintptr address)
{
    const ModuleRange range = moduleRange(address);
    return static_cast<quint64>(range.low) * 31 + range.high; // where it is, and how large
}

#  if defined(_M_X64)
namespace {

/// @brief Where the function that @p core exports as @p name starts, or 0: past the jump that
///        a debug build's linker puts in front of it.
quintptr exportedFunction(HMODULE core, const char *name)
{
    const auto *at = reinterpret_cast<const quint8 *>(GetProcAddress(core, name));
    if (at != nullptr && *at == 0xe9) {
        qint32 distance = 0;
        std::memcpy(&distance, at + 1, sizeof distance);
        at += 5 + distance;
    }
    return reinterpret_cast<quintptr>(at);
}

} // namespace
#  endif

QString landmarkName([[maybe_unused]] quintptr pc)
{
#  if defined(_M_X64)
    // By their exported names; a function not found (another Qt, a static one) names nothing.
    struct Landmark
    {
        const char *exported;
        const char *name;
    };
    static constexpr std::array<Landmark, 10> kLandmarks{ {
            { "?notifyInternal2@QCoreApplication@@CA_NPEAVQObject@@PEAVQEvent@@@Z",
              "QCoreApplication::notifyInternal2(QObject*, QEvent*)" },
            { "?exec@QEventLoop@@QEAAHV?$QFlags@W4ProcessEventsFlag@QEventLoop@@@@@Z",
              "QEventLoop::exec(QFlags<QEventLoop::ProcessEventsFlag>)" },
            { "?processEvents@QEventLoop@@QEAA_NV?$QFlags@W4ProcessEventsFlag@QEventLoop@@@@@Z",
              "QEventLoop::processEvents(QFlags<QEventLoop::ProcessEventsFlag>)" },
            { "?processEvents@QCoreApplication@@SAXV?$QFlags@W4ProcessEventsFlag@QEventLoop@@@@@Z",
              "QCoreApplication::processEvents(QFlags<QEventLoop::ProcessEventsFlag>)" },
            { "?processEvents@QCoreApplication@@SAXV?$QFlags@W4ProcessEventsFlag@QEventLoop@@@@H@Z",
              "QCoreApplication::processEvents(QFlags<QEventLoop::ProcessEventsFlag>, int)" },
            { "?processEvents@QEventDispatcherWin32@@UEAA_NV?$QFlags@W4ProcessEventsFlag@"
              "QEventLoop@@@@@Z",
              "QEventDispatcherWin32::processEvents(QFlags<QEventLoop::ProcessEventsFlag>)" },
            // What emits signals, `destroyed` above all: what one sets off is another's doing.
            { "?activate@QMetaObject@@SAXPEAVQObject@@HPEAPEAX@Z",
              "QMetaObject::activate(QObject*, int, void**)" },
            { "?activate@QMetaObject@@SAXPEAVQObject@@PEBU1@HPEAPEAX@Z",
              "QMetaObject::activate(QObject*, QMetaObject const*, int, void**)" },
            { "?activate@QMetaObject@@SAXPEAVQObject@@HHPEAPEAX@Z",
              "QMetaObject::activate(QObject*, int, int, void**)" },
            { "?destroyed@QObject@@QEAAXPEAV1@@Z", "QObject::destroyed(QObject*)" },
    } };
    static const std::array<quintptr, kLandmarks.size()> starts = [] {
        std::array<quintptr, kLandmarks.size()> found{ };
        HMODULE core = nullptr;
        if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS
                                        | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                reinterpret_cast<LPCWSTR>(&QObject::staticMetaObject), &core)) {
            return found;
        }
        for (std::size_t i = 0; i < found.size(); ++i)
            found[i] = exportedFunction(core, kLandmarks[i].exported);
        return found;
    }();
    const quintptr start = functionEntry(pc - 1);
    if (start == 0)
        return { };
    for (std::size_t i = 0; i < starts.size(); ++i) {
        if (starts[i] == start)
            return QString::fromLatin1(kLandmarks[i].name);
    }
    // The destructors that hide a visible window (design 0151). Sonde::Core doesn't link their
    // libraries, so they are looked for in the module that the frame is in.
    static constexpr std::array<Landmark, 4> kDestructors{ {
            { "??1QWidget@@UEAA@XZ", "QWidget::~QWidget()" },
            { "??1QDialog@@UEAA@XZ", "QDialog::~QDialog()" },
            { "??1QWindow@@UEAA@XZ", "QWindow::~QWindow()" },
            { "??1QQuickWindow@@UEAA@XZ", "QQuickWindow::~QQuickWindow()" },
    } };
    HMODULE module = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                            reinterpret_cast<LPCWSTR>(start), &module)) {
        return { };
    }
    const auto release = qScopeGuard([module] { FreeLibrary(module); });
    for (const Landmark &destructor : kDestructors) {
        if (exportedFunction(module, destructor.exported) == start)
            return QString::fromLatin1(destructor.name);
    }
#  endif
    return { };
}

namespace {

#else

/// @brief The module that contains an address: unknown on this platform.
ModuleFacts moduleFacts(quintptr)
{
    return { };
}

/// @brief A frame's certain name: none on this platform.
FrameFacts frameFacts(quintptr, bool)
{
    return { };
}

/// @brief The start of the function that contains an address: unknown on this platform.
quintptr functionStart(quintptr)
{
    return 0;
}

} // namespace

ModuleRange moduleRange(quintptr)
{
    return { };
}

quint64 loadedModulesMark(quintptr)
{
    return 0;
}

QString landmarkName(quintptr)
{
    return { };
}

namespace {

#endif
// NOLINTEND(performance-no-int-to-ptr, cppcoreguidelines-pro-type-reinterpret-cast, cppcoreguidelines-pro-bounds-pointer-arithmetic, cppcoreguidelines-pro-bounds-avoid-unchecked-container-access, cppcoreguidelines-pro-bounds-constant-array-index, cppcoreguidelines-avoid-non-const-global-variables, cppcoreguidelines-pro-type-union-access, cppcoreguidelines-pro-type-cstyle-cast, cppcoreguidelines-pro-type-vararg, modernize-avoid-c-arrays, cppcoreguidelines-avoid-c-arrays, hicpp-signed-bitwise, bugprone-signed-bitwise, readability-function-cognitive-complexity)

} // namespace

namespace {

bool isLibraryModule(const QJsonObject &module);
bool isQtPlugin(const QJsonObject &module);
bool isBuiltHere(const QJsonObject &module, quintptr base);

#if defined(Q_OS_LINUX)
/// @brief A module as it was when the loader was asked.
struct LoadedModule
{
    quintptr base = 0; ///< Its lowest address.
    QString path; ///< Its file; empty for the program.
};

/// @brief The modules loaded. Copied while the loader holds its lock: one may be unloaded, and
///        its name freed, right after.
QList<LoadedModule> loadedModules()
{
    QList<LoadedModule> out;
    dl_iterate_phdr(
            [](dl_phdr_info *info, size_t, void *data) -> int {
                LoadedModule module{ ~static_cast<quintptr>(0),
                                     QString::fromLocal8Bit(info->dlpi_name) };
                for (int i = 0; i < info->dlpi_phnum; ++i) {
                    // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-pointer-arithmetic): the loader's array
                    const ElfW(Phdr) &ph = info->dlpi_phdr[i];
                    if (ph.p_type == PT_LOAD) {
                        module.base = qMin(module.base,
                                           static_cast<quintptr>(info->dlpi_addr + ph.p_vaddr));
                    }
                }
                static_cast<QList<LoadedModule> *>(data)->append(module);
                return 0;
            },
            &out);
    return out;
}
#elif defined(Q_OS_WIN)
/// @brief An address in the code of each module loaded.
QList<quintptr> loadedCode()
{
    QList<quintptr> out;
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, GetCurrentProcessId());
    if (snapshot == INVALID_HANDLE_VALUE)
        return out;
    MODULEENTRY32W entry = { };
    entry.dwSize = sizeof entry;
    for (BOOL more = Module32FirstW(snapshot, &entry); more; more = Module32NextW(snapshot, &entry))
        out.append(reinterpret_cast<quintptr>(entry.modBaseAddr) + 0x1000); // past the headers
    CloseHandle(snapshot);
    return out;
}
#endif

} // namespace

void readApplicationsTables([[maybe_unused]] const std::function<bool()> &stop)
{
#if defined(Q_OS_LINUX)
    const QList<LoadedModule> modules = loadedModules();
    for (const LoadedModule &module : modules) {
        if (stop())
            return;
        QJsonObject facts{ { QStringLiteral("name"), QFileInfo(module.path).fileName() },
                           { QStringLiteral("path"), module.path } };
        // The module may be gone by now: its build ID is read only while the loader has it.
        if (isBuiltHere(facts, module.base))
            facts.insert(QStringLiteral("own"), true);
        if (!isLibraryModule(facts) && !isQtPlugin(facts)) {
            ElfSymbols::nameAt(module.base, module.path, module.base,
                               [&module] { return elfBuildId(module.base); });
        }
    }
#elif defined(Q_OS_WIN)
    FrameNamer namer(FrameNamer::Tables::Applications);
    const QList<quintptr> code = loadedCode();
    for (const quintptr address : code) {
        if (stop())
            return;
        RawStack stack;
        stack.pcs.front() = address;
        stack.count = 1;
        namer.frames(stack);
    }
#endif
}

int FrameNamer::moduleIndex(quintptr pc, quintptr &base)
{
    // Most frames are in a module already seen: check those first, by the facts below.
    const ModuleFacts facts = moduleFacts(pc);
    if (facts.base == 0)
        return -1;
    base = facts.base;
    const auto known = m_bases.indexOf(facts.base);
    if (known >= 0)
        return static_cast<int>(known);
    m_bases.append(facts.base);
    QJsonObject module{ { QStringLiteral("name"), QFileInfo(facts.path).fileName() },
                        { QStringLiteral("path"), facts.path },
                        { QStringLiteral("base"), hex(facts.base) },
                        { QStringLiteral("buildId"), facts.buildId } };
    if (isBuiltHere(module, facts.base))
        module.insert(QStringLiteral("own"), true);
    m_modules.append(module);
    m_readable.append(m_tables == Tables::All || (!isLibraryModule(module) && !isQtPlugin(module)));
    return static_cast<int>(m_modules.size() - 1);
}

QJsonArray FrameNamer::frames(const RawStack &stack)
{
    QJsonArray out;
    for (int i = 0; i < stack.count; ++i) {
        // A link-register frame in the same function as the frame before it is a stale
        // value, not the caller.
        if (i == stack.linkRegisterIndex && i > 0) {
            const quintptr here = functionStart(lookupAddress(stack, i - 1));
            if (here != 0 && here == functionStart(lookupAddress(stack, i)))
                continue;
        }
        const quintptr address = lookupAddress(stack, i);
        quintptr base = 0;
        const int module = moduleIndex(address, base);
        QJsonObject frame;
        if (module < 0) {
            frame.insert(QStringLiteral("address"), hex(stack.pcs.at(static_cast<std::size_t>(i))));
            out.append(frame);
            continue;
        }
        frame.insert(QStringLiteral("module"), module);
        frame.insert(QStringLiteral("offset"),
                     static_cast<qint64>(stack.pcs.at(static_cast<std::size_t>(i)) - base));
        const FrameFacts facts = frameFacts(address, m_readable.at(module));
        if (!facts.name.isEmpty())
            frame.insert(QStringLiteral("name"), facts.name);
        if (!facts.file.isEmpty()) {
            frame.insert(QStringLiteral("file"), facts.file);
            frame.insert(QStringLiteral("line"), facts.line);
        }
        out.append(frame);
    }
    return out;
}

namespace {

/// @brief @p name with its parameter list elided: "Ns::Class::method(…) const". The
///        parameter list is the last parenthesised group outside template arguments
///        ("(anonymous namespace)" and "operator()" come before it).
QString shortName(const QString &name)
{
    qsizetype open = -1;
    qsizetype close = -1;
    int angles = 0;
    int parens = 0;
    qsizetype groupStart = -1;
    for (qsizetype i = 0; i < name.size(); ++i) {
        const QChar c = name.at(i);
        if (c == QLatin1Char('<')) {
            ++angles;
        } else if (c == QLatin1Char('>') && angles > 0) {
            --angles;
        } else if (c == QLatin1Char('(') && angles == 0) {
            if (parens == 0)
                groupStart = i;
            ++parens;
        } else if (c == QLatin1Char(')') && angles == 0 && parens > 0) {
            --parens;
            if (parens == 0) {
                open = groupStart;
                close = i;
            }
        }
    }
    if (open < 0 || close - open <= 1)
        return name;
    return name.left(open + 1) + QChar(0x2026) + name.mid(close);
}

/// @brief Whether @p module (an entry of FrameNamer::modules()) is by its name Qt's, Sonde's or a
///        runtime of the compiler's, wherever it is installed.
bool isKnownLibrary(const QJsonObject &module)
{
    return Detail::isKnownLibrary(module.value(QStringLiteral("name")).toString());
}

/// @brief Whether @p module is where the system's libraries are installed.
bool isInSystemFolder(const QJsonObject &module)
{
    return Detail::isInSystemFolder(module.value(QStringLiteral("path")).toString());
}

/// @brief Whether @p module (an entry of FrameNamer::modules()) is Qt's or the system's.
bool isLibraryModule(const QJsonObject &module)
{
    return isKnownLibrary(module)
            || (isInSystemFolder(module) && !module.value(QStringLiteral("own")).toBool());
}

/// @brief Whether @p module, loaded at @p base, is a library that was built here and installed
///        among the system's: distributions strip theirs, so one that still has its symbol table
///        is the user's (Linux only).
bool isBuiltHere([[maybe_unused]] const QJsonObject &module, [[maybe_unused]] quintptr base)
{
#if defined(Q_OS_LINUX)
    return isInSystemFolder(module) && !isKnownLibrary(module) && !isQtPlugin(module)
            && ElfSymbols::hasNames(module.value(QStringLiteral("path")).toString(),
                                    [base] { return elfBuildId(base); });
#else
    return false;
#endif
}

/// @brief Where @p name (demangled) goes on after a return type written as `decltype(…)`, whose
///        expression may have anything in it; 0 if it doesn't start with one.
qsizetype afterDecltype(const QString &name)
{
    if (!name.startsWith(QLatin1StringView("decltype(")))
        return 0;
    int parens = 0;
    for (qsizetype i = 0; i < name.size(); ++i) {
        if (name.at(i) == QLatin1Char('(')) {
            ++parens;
        } else if (name.at(i) == QLatin1Char(')') && --parens == 0) {
            return i + 1;
        }
    }
    return 0;
}

/// @brief The qualified name of the function @p name (demangled) names: the last word
///        before the parameter list, outside template arguments, since a template's
///        demangled name starts with its return type.
QStringView qualifiedName(const QString &name)
{
    // The qualified name is the last word before the parameter list, outside template
    // arguments: a template's demangled name starts with its return type. DbgHelp's has a
    // space in quotes: "Sonde::`anonymous namespace'::click".
    int angles = 0;
    bool quoted = false;
    qsizetype wordStart = afterDecltype(name);
    for (qsizetype i = wordStart; i < name.size(); ++i) {
        const QChar c = name.at(i);
        if (c == QLatin1Char('`') || (quoted && c == QLatin1Char('\''))) {
            quoted = c == QLatin1Char('`');
        } else if (quoted) {
            continue;
        } else if (c == QLatin1Char('<')) {
            ++angles;
        } else if (c == QLatin1Char('>') && angles > 0) {
            --angles;
        } else if (angles == 0 && c == QLatin1Char(' ')) {
            wordStart = i + 1;
        } else if (angles == 0 && c == QLatin1Char('(')) {
            break;
        }
    }
    return QStringView(name).mid(wordStart);
}

/// @brief The qualified name of the function @p name (demangled); for a lambda, as MSVC names it,
///        that of the function it is in: "`QtPrivate::FunctorCall<...>::call'::`2'::<lambda_1>".
QStringView enclosingName(const QString &name)
{
    const QStringView qualified = qualifiedName(name);
    return qualified.startsWith(QLatin1Char('`')) ? qualified.mid(1) : qualified;
}

/// @brief Whether @p name (demangled) is a function in the C++ standard library's namespaces.
bool isStandardLibraryFunction(const QString &name)
{
    const QStringView qualified = enclosingName(name);
    static const std::array<QLatin1StringView, 4> prefixes{
        QLatin1StringView("std::"),
        QLatin1StringView("__gnu_cxx::"),
        QLatin1StringView("__cxxabiv1::"),
        QLatin1StringView("__cxx"),
    };
    return std::any_of(prefixes.cbegin(), prefixes.cend(),
                       [&qualified](QLatin1StringView p) { return qualified.startsWith(p); });
}

/// @brief Whether @p name is a function of a sanitizer's runtime, which is linked into the
///        application's own module: "__tsan::ProcessPendingSignals()", "__interceptor_poll",
///        "sighandler(int, __sanitizer::__sanitizer_siginfo*, void*)".
bool isSanitizerFunction(const QString &name)
{
    static const QRegularExpression runtime(
            QStringLiteral("^_+(interceptor_|sanitizer|[atml]san|hwasan|ubsan)"));
    return runtime.matchView(qualifiedName(name)).hasMatch()
            || name.startsWith(QLatin1StringView("sighandler(int, __sanitizer::"));
}

/// @brief Qt's classes that every application has, for a regular expression: defining one of
///        its own would clash with Qt's (design 0152).
constexpr QLatin1StringView kQtsOwnClasses(
        "Q(String|StringView|AnyStringView|Latin1String|Latin1StringView|Char|Latin1Char|ByteArray|"
        "ByteArrayView|ArrayData|AtomicInt|BasicMutex|Mutex|Variant|Point|PointF|Size|SizeF|Rect|"
        "RectF|Line|LineF|Margins|MarginsF|Color|Date|Time|DateTime|Url|ModelIndex|MetaType|"
        "MetaObject|Object|Event|Debug)");

/// @brief Whether @p function (as qualifiedName() gives it) is Qt's or the C++ library's, though
///        outside their classes: a `qt_` helper, one of the compiler's, whose names start with
///        "__", or an operator or qHash() that takes none of the application's types.
bool isLibraryHelper(QStringView function)
{
    static const QRegularExpression onTheirTypes(
            QStringLiteral(
                    "^(operator[^\\w\\s(]+|qHash|comparesEqual|compareThreeWay)\\("
                    "((%1|std::[\\w:]+(<[^()]*>)?|bool|int|char\\w*|float|double|"
                    "(unsigned |long )*(char|short|int|long))( const|[&*])*(, |(?=\\))))+\\)")
                    .arg(kQtsOwnClasses));
    return function.startsWith(QLatin1StringView("qt_"))
            || function.startsWith(QLatin1StringView("__"))
            || onTheirTypes.matchView(function).hasMatch();
}

/// @brief Whether @p name (demangled) is Qt's inline code or Sonde's, which a frame in the
///        application's own module can be (design 0085): a function in Qt's namespaces, a
///        member of a Qt class template (a scope `Q`, a capital letter and template arguments,
///        such as `QList<QString>::`), one of a Qt class that every application has or outside
///        any class (design 0152), or one in `Sonde::`. Another Qt class that isn't a template
///        is left alone: an application may name its own like that.
bool isQtOrSondeInlineFunction(const QString &name)
{
    const QStringView qualified = enclosingName(name);
    static const std::array<QLatin1StringView, 7> prefixes{
        QLatin1StringView("QtPrivate::"),
        QLatin1StringView("QtMetaContainerPrivate::"),
        QLatin1StringView("QHashPrivate::"),
        QLatin1StringView("QtGlobalStatic::"),
        QLatin1StringView("QtSharedPointer::"),
        QLatin1StringView("Sonde::"),
        QLatin1StringView("Qt::"),
    };
    if (std::any_of(prefixes.cbegin(), prefixes.cend(),
                    [&qualified](QLatin1StringView p) { return qualified.startsWith(p); })) {
        return true;
    }
    static const QRegularExpression qtClass(
            QStringLiteral("^(Q[A-Z]\\w*<|%1::)").arg(kQtsOwnClasses));
    // The C++ library's operators have a space in their names, where qualifiedName() would cut.
    return qtClass.matchView(qualified).hasMatch() || isLibraryHelper(qualifiedName(name))
            || name.startsWith(QLatin1StringView("operator new"))
            || name.startsWith(QLatin1StringView("operator delete"));
}

/// @brief One frame as a line of text.
QString frameLine(const QJsonObject &frame, const QJsonArray &modules)
{
    if (frame.contains(QStringLiteral("asBefore"))) {
        return QStringLiteral("... %1 frames as before")
                .arg(frame.value(QStringLiteral("folded")).toInt());
    }
    if (frame.contains(QStringLiteral("folded"))) {
        QStringList names;
        for (const auto &m : frame.value(QStringLiteral("modules")).toArray())
            names << m.toString();
        return QStringLiteral("... %1 frames in %2")
                .arg(frame.value(QStringLiteral("folded")).toInt())
                .arg(names.join(QStringLiteral(", ")));
    }
    if (frame.contains(QStringLiteral("qml"))) {
        const QString file = frame.value(QStringLiteral("file")).toString();
        return QStringLiteral("%1  (%2:%3)")
                .arg(frame.value(QStringLiteral("name")).toString(),
                     file.mid(file.lastIndexOf(QLatin1Char('/')) + 1))
                .arg(frame.value(QStringLiteral("line")).toInt());
    }
    if (!frame.contains(QStringLiteral("module")))
        return frame.value(QStringLiteral("address")).toString();
    const QString module = modules.at(frame.value(QStringLiteral("module")).toInt())
                                   .toObject()
                                   .value(QStringLiteral("name"))
                                   .toString();
    const QString name = frame.value(QStringLiteral("name")).toString();
    if (name.isEmpty()) {
        return module + QLatin1Char('+')
                + hex(static_cast<quintptr>(frame.value(QStringLiteral("offset")).toInteger()));
    }
    QString line = shortName(name) + QStringLiteral("  (") + module;
    const QString file = frame.value(QStringLiteral("file")).toString();
    if (!file.isEmpty()) {
        line += QStringLiteral(", ") + QFileInfo(file).fileName() + QLatin1Char(':')
                + QString::number(frame.value(QStringLiteral("line")).toInt());
    }
    return line + QLatin1Char(')');
}

/// @brief What identifies a sample's frames, to fold identical samples.
QJsonArray frameKeys(const QJsonArray &frames)
{
    QJsonArray keys;
    for (const auto &f : frames) {
        const QJsonObject o = f.toObject();
        if (o.contains(QStringLiteral("folded"))) {
            keys.append((o.contains(QStringLiteral("asBefore")) ? QStringLiteral("before %1")
                                                                : QStringLiteral("folded %1"))
                                .arg(o.value(QStringLiteral("folded")).toInt()));
            continue;
        }
        keys.append(o.contains(QStringLiteral("address"))
                            ? o.value(QStringLiteral("address"))
                            : QJsonValue(QString::number(o.value(QStringLiteral("module")).toInt())
                                         + QLatin1Char('+')
                                         + QString::number(
                                                 o.value(QStringLiteral("offset")).toInteger())));
    }
    return keys;
}

/// @brief @p run, library frames and runs of them already folded, as one folded entry.
QJsonObject foldedRun(const QJsonArray &run, const QJsonArray &modules)
{
    QStringList names;
    qint64 count = 0;
    for (const auto &f : run) {
        const QJsonObject frame = f.toObject();
        if (frame.contains(QStringLiteral("folded"))) {
            count += frame.value(QStringLiteral("folded")).toInteger();
            for (const auto &name : frame.value(QStringLiteral("modules")).toArray())
                names << name.toString();
        } else {
            ++count;
            names << modules.at(frame.value(QStringLiteral("module")).toInt())
                             .toObject()
                             .value(QStringLiteral("name"))
                             .toString();
        }
    }
    names.removeDuplicates();
    return { { QStringLiteral("folded"), count },
             { QStringLiteral("modules"), QJsonArray::fromStringList(names) } };
}

} // namespace

namespace {

/// @brief Whether @p frame's code is the libraries': Qt's, the system's, Sonde's, or a template
///        of the C++ library's or Qt's in the application's own module.
bool isLibraryFrame(const QJsonObject &frame, const QJsonObject &module)
{
    const QString name = frame.value(QStringLiteral("name")).toString();
    return isLibraryModule(module) || isStandardLibraryFunction(name)
            || isQtOrSondeInlineFunction(name) || isSanitizerFunction(name);
}

/// @brief The function's own name in @p name (demangled), without its scopes, template
///        arguments and parameters: "changed" of "(anonymous namespace)::Document::changed(int)".
QString ownName(const QString &name)
{
    QString plain = name;
    // Its parentheses aren't a parameter list's.
    plain.remove(QLatin1StringView("(anonymous namespace)::"));
    QString path = qualifiedName(plain).toString();
    path.truncate(path.indexOf(QRegularExpression(QStringLiteral("[(<]|$"))));
    return path.mid(path.lastIndexOf(QLatin1Char(':')) + 1);
}

/// @brief Whether @p name (demangled) is @p function, whatever its parameters: DbgHelp's names
///        have none.
bool isFunction(const QString &name, QLatin1StringView function)
{
    return name.startsWith(function)
            && (name.size() == function.size() || name.at(function.size()) == QLatin1Char('('));
}

/// @brief Whether the function @p name runs an event loop.
bool runsEventLoop(const QString &name)
{
    if (!name.contains(QLatin1StringView("::"))) {
        return name == QLatin1StringView("CFRunLoopRunSpecific")
                || name.startsWith(QLatin1StringView("g_main_context_"));
    }
    static const QRegularExpression dispatcher(
            QStringLiteral("EventDispatcher\\w*::processEvents(\\(|$)"));
    return isFunction(name, QLatin1StringView("QEventLoop::exec"))
            || isFunction(name, QLatin1StringView("QEventLoop::processEvents"))
            || isFunction(name, QLatin1StringView("QCoreApplication::processEvents"))
            || dispatcher.match(name).hasMatch();
}

/// @brief Whether @p function (as qualifiedName() gives it), in @p module, is Sonde's: by its
///        namespace, as a static Sonde is in the application's module, or by its library.
bool isSondes(QStringView function, const QJsonObject &module)
{
    static const QRegularExpression library(
            QStringLiteral("^(lib)?sonde(core|gui|widgets|quick|embedded)([._-]|$)"),
            QRegularExpression::CaseInsensitiveOption);
    return function.startsWith(QLatin1StringView("Sonde::"))
            || library.match(module.value(QStringLiteral("name")).toString()).hasMatch();
}

/// @brief Whether @p module is a plugin of Qt's own kinds, such as a platform's or a style's:
///        not the application's code, wherever Qt is installed.
bool isQtPlugin(const QJsonObject &module)
{
    static const QRegularExpression plugin(
            QStringLiteral("/(platforms|platformthemes|platforminputcontexts|styles|iconengines|"
                           "generic|xcbglintegrations|egldeviceintegrations|wayland-[a-z-]+)/"
                           "[^/]+$"));
    return plugin.match(QDir::fromNativeSeparators(module.value(QStringLiteral("path")).toString()))
            .hasMatch();
}

/// @brief Whether the frame's function, in a library the system has installed, may still be
///        the application's: a C++ function that is neither Qt's, Sonde's nor the C++
///        library's. A packaged application's own libraries are there.
bool maybeApplications(const QJsonObject &frame, const QJsonObject &module)
{
    const QString name = frame.value(QStringLiteral("name")).toString();
    const QString path = module.value(QStringLiteral("path")).toString();
    static const QRegularExpression qtOrSonde(QStringLiteral("^(lib)?(qt\\d*[a-z]|sonde)"),
                                              QRegularExpression::CaseInsensitiveOption);
    return name.contains(QLatin1StringView("::"))
            && (path.startsWith(QLatin1StringView("/usr/lib")) || isPackagedLibrary(path.toLower()))
            && !qtOrSonde.match(module.value(QStringLiteral("name")).toString()).hasMatch()
            && !isStandardLibraryFunction(name) && !isQtOrSondeInlineFunction(name);
}

} // namespace

QString shortFunctionName(const QString &name)
{
    return shortName(name);
}

namespace {

/// @brief Whether @p function (as qualifiedName() gives it) is under events without causing
///        any: a template of QMetaObject's, which only Qt has and is in the application's
///        module; or an application's QApplication::notify(), which is under every event.
///        @p caller is the name of the function that called it: DbgHelp's names have no
///        parameters to tell that notify() from another by.
bool neverCauses(QStringView function, const QString &caller)
{
    return function.startsWith(QLatin1StringView("QMetaObject::"))
            || function.endsWith(QLatin1StringView("::notify(QObject*, QEvent*)"))
            || (function.endsWith(QLatin1StringView("::notify"))
                && isFunction(caller, QLatin1StringView("QCoreApplication::notifyInternal2")));
}

/// @brief Whether the function @p name (demangled) is the destructor of one of @p classes.
bool isDestructorOf(const QString &name, const QStringList &classes)
{
    if (classes.isEmpty())
        return false;
    // MSVC's delete calls "Report::`scalar deleting destructor'", which calls the other.
    static const QRegularExpression deleting(
            QStringLiteral("(\\w+)::`(scalar|vector) deleting destructor'(\\(|$)"));
    QString destroyed = deleting.match(name).captured(1);
    if (destroyed.isEmpty()) {
        const QString own = ownName(name);
        if (!own.startsWith(QLatin1Char('~')))
            return false;
        destroyed = own.mid(1);
    }
    return std::any_of(classes.cbegin(), classes.cend(), [&destroyed](const QString &c) {
        return destroyed == QStringView(c).mid(c.lastIndexOf(QLatin1Char(':')) + 1);
    });
}

/// @brief Whether the function @p name of @p module, in a stack, isn't what an application would
///        call the cause: one of a plugin of Qt's, or the object's own destructor.
bool isPassedOver(const QString &name, const QJsonObject &module, const QStringList &classes)
{
    return isQtPlugin(module) || isDestructorOf(name, classes);
}

/// @brief What a function of Qt's has to do with a widget being shown, hidden or deleted.
enum class Part {
    Carries, ///< Carries it out, or delivers an event: says nothing.
    Hints, ///< Carries it out, but says how: closed, or a dialog that was done.
    Destroys, ///< Is a widget's or window's destructor.
    Decides, ///< Anything else: it decided to.
};

/// @brief The part of Qt's function @p function (as qualifiedName() gives it).
Part partOf(QStringView function)
{
    static const QRegularExpression destroys(QStringLiteral("^(Q\\w+)::~\\1(\\(|$)"));
    static const QRegularExpression hints(
            QStringLiteral("^(Q\\w+::closeEvent|QDialog::(done|accept|reject)|QMenu::(popup|exec)|"
                           "QComboBox::(showPopup|hidePopup))(\\(|$)"));
    // Private classes have names only where Qt isn't stripped, so they never decide.
    static const QRegularExpression carries(QStringLiteral(
            "^(Q\\w*Private::|QWindowSystem\\w*|QWidgetWindow::|QCoreApplication::|QTest::|"
            "QtPrivate::|QMetaObject::|QMetaMethod::|Q\\w*MetaCallEvent::|QObject::|doActivate<|"
            "operator |"
            "Q\\w+::(setVisible|setHidden|show|show(Normal|Maximized|Minimized|FullScreen)|hide|"
            "close|event|notify|destroy)(\\(|$))"));
    if (destroys.matchView(function).hasMatch())
        return Part::Destroys;
    if (hints.matchView(function).hasMatch())
        return Part::Hints;
    if (carries.matchView(function).hasMatch() || !function.startsWith(u'Q'))
        return Part::Carries;
    return Part::Decides;
}

/// @brief Whether the function @p name of @p module, one of Qt's, is what emits signals. A
///        stripped QtCore has no name for doActivate(), so there any without one may be.
bool emitsSignals(const QString &name, const QJsonObject &module)
{
    if (name.isEmpty()) {
        return module.value(QStringLiteral("name")).toString().contains(QLatin1StringView("Core"));
    }
    return qualifiedName(name).startsWith(QLatin1StringView("doActivate<"))
            || isFunction(name, QLatin1StringView("QMetaObject::activate"))
            || isFunction(name, QLatin1StringView("QObject::destroyed"));
}

} // namespace

int causeIn(const QJsonArray &frames, const QJsonArray &modules, const QString &signal,
            const QStringList &classes)
{
    int installed = -1; // nearest in a library of the system's that may be the application's
    int inlined = -1; // nearest in the application's module, and maybe a Qt class's
    // Such as QWidget::setFocus(), which a debug build doesn't inline.
    static const QRegularExpression qtClass(QStringLiteral("^Q[A-Z]\\w*::"));
    bool emitter = signal.isEmpty(); // past the signal's own function, or no signal
    for (int i = 0; i < frames.size(); ++i) {
        const QJsonObject frame = frames.at(i).toObject();
        const QString name = frame.value(QStringLiteral("name")).toString();
        if (runsEventLoop(name))
            break;
        const QStringView function = qualifiedName(name);
        const QJsonObject module =
                modules.at(frame.value(QStringLiteral("module")).toInt(-1)).toObject();
        // Below Sonde's own code is what let it in: the event is a tool's doing.
        if (isSondes(function, module))
            return installed;
        const QString caller = frames.at(i + 1).toObject().value(QStringLiteral("name")).toString();
        if (!frame.contains(QStringLiteral("module")) || neverCauses(function, caller))
            continue;
        if (!emitter && ownName(name) == signal) {
            emitter = true;
            continue;
        }
        if (isPassedOver(name, module, classes))
            continue;
        if (!isLibraryFrame(frame, module)) {
            if (!qtClass.matchView(function).hasMatch())
                return i;
            if (inlined < 0)
                inlined = i;
        }
        if (installed < 0 && maybeApplications(frame, module))
            installed = i;
    }
    return inlined >= 0 ? inlined : installed;
}

Decision decidedIn(const QJsonArray &frames, const QJsonArray &modules)
{
    Decision decision;
    int hint = -1;
    int closeEvent = -1; // the last close event's handler
    bool carriedOut = true; // nothing but the carrying out so far
    bool emitted = false; // the frame above is Qt's emitting a signal
    for (int i = 0; i < frames.size(); ++i) {
        const QJsonObject frame = frames.at(i).toObject();
        const QString name = frame.value(QStringLiteral("name")).toString();
        const QStringView function = qualifiedName(name);
        const QJsonObject module =
                modules.at(frame.value(QStringLiteral("module")).toInt(-1)).toObject();
        if (runsEventLoop(name) || isSondes(function, module))
            break;
        decision.end = i + 1;
        if (name.isEmpty()) {
            emitted = emitsSignals(name, module);
            continue;
        }
        if (!isLibraryFrame(frame, module)) {
            carriedOut = false; // the application's: causeIn() has it
            continue;
        }
        const Part part = partOf(function);
        // Below a close(), the close event was only its way of closing.
        if (hint == closeEvent
            && (isFunction(name, QLatin1StringView("QWindow::close"))
                || isFunction(name, QLatin1StringView("QWidget::close"))))
            hint = i;
        // A signal's own function, or its emitter where the call to that was a jump.
        const bool signal = std::exchange(emitted, emitsSignals(name, module));
        // What a signal of a destructor's sets off, `destroyed` above all, is another's.
        carriedOut = carriedOut && !emitted;
        if (part == Part::Destroys) {
            // One without a name emitted a signal only if the destructor called it: further up, or
            // at the top, it delivered an event, such as the closing's.
            const bool itsSignal = signal && i > 1;
            decision.destroying = decision.destroying || (carriedOut && !itsSignal);
        } else if (part == Part::Hints || (part == Part::Decides && signal)) {
            hint = i;
            if (ownName(name) == QLatin1StringView("closeEvent"))
                closeEvent = i;
        } else if (part == Part::Decides) {
            decision.frame = i;
            decision.certain = true;
            return decision;
        }
    }
    decision.frame = hint;
    return decision;
}

QString plainFunctionName(const QString &name)
{
    const QStringView function = qualifiedName(name);
    const qsizetype open = function.indexOf(QLatin1Char('('));
    return function.left(open < 0 ? function.size() : open).toString() + QStringLiteral("()");
}

QString formatFrames(const QJsonArray &frames, const QJsonArray &modules, const QString &indent,
                     const QString &afterFirstFolded)
{
    QStringList lines;
    bool said = afterFirstFolded.isEmpty();
    for (const auto &frame : frames) {
        const QJsonObject o = frame.toObject();
        QString line = indent + frameLine(o, modules);
        if (!said && o.contains(QStringLiteral("folded"))
            && !o.contains(QStringLiteral("asBefore"))) {
            line += afterFirstFolded;
            said = true;
        }
        lines << line;
    }
    return lines.join(QLatin1Char('\n'));
}

namespace {

/// @brief The library frames that foldFrames() keeps at the top.
struct KeptAtTop
{
    qsizetype first = 0; ///< How many of the first.
    qsizetype called = -1; ///< The index of one more, or -1.
};

/// @brief What to keep above the application's function in @p frames, top first (design 0152):
///        the frame it called, and the top one if the function is near, or else the top five.
///        A run already folded counts as its frames.
KeptAtTop keptAbove(const QJsonArray &frames, const QJsonArray &modules)
{
    // As in causeIn(): a class named like Qt's may be the application's, or Qt's inline code. So
    // may a function without a name.
    static const QRegularExpression likeQts(QStringLiteral("^Q[A-Z]\\w*::"));
    KeptAtTop maybe{ kTopFramesKept, -1 }; // for the nearest of those
    bool isNear = true;
    qsizetype depth = 0;
    for (qsizetype i = 0; i < frames.size(); ++i) {
        const QJsonObject frame = frames.at(i).toObject();
        if (const int folded = frame.value(QStringLiteral("folded")).toInt(); folded > 0) {
            if (frame.contains(QStringLiteral("asBefore")))
                break;
            // Right below the top it was folded so because the function is near.
            isNear = isNear && i == 1;
            depth += folded;
            continue;
        }
        isNear = isNear && ++depth <= kNearFrames;
        if (!isNear && maybe.called >= 0)
            break; // the near one, then
        const QString name = frame.value(QStringLiteral("name")).toString();
        if (runsEventLoop(name))
            break; // what is further down called none of this
        if (!frame.contains(QStringLiteral("module")))
            continue; // an address alone: compiled at run time, or unknown
        const int module = frame.value(QStringLiteral("module")).toInt();
        const QStringView function = qualifiedName(name);
        const QString caller = frames.at(i + 1).toObject().value(QStringLiteral("name")).toString();
        if (isLibraryFrame(frame, modules.at(module).toObject()) || neverCauses(function, caller))
            continue;
        const KeptAtTop kept{ isNear ? 1 : kTopFramesKept, i - 1 };
        if (!name.isEmpty() && !likeQts.matchView(function).hasMatch())
            return kept;
        if (maybe.called < 0)
            maybe = kept;
    }
    return maybe;
}

/// @brief foldLibraryFrames() for the first frames of a stack, or all.
/// @param whole Whether @p frames reach the stack's bottom, whose frame is kept.
QJsonArray foldFrames(const QJsonArray &frames, const QJsonArray &modules, KeptAtTop kept,
                      bool whole)
{
    const auto moduleOf = [&modules](const QJsonObject &frame) {
        return modules.at(frame.value(QStringLiteral("module")).toInt()).toObject();
    };
    const auto isLibrary = [&](const QJsonObject &frame) {
        if (frame.contains(QStringLiteral("folded")))
            return !frame.contains(QStringLiteral("asBefore"));
        if (!frame.contains(QStringLiteral("module")))
            return false; // an address alone: unknown, so kept
        return isLibraryFrame(frame, moduleOf(frame));
    };
    QJsonArray out;
    QJsonArray run; // library frames not yet added
    const auto flush = [&] {
        if (run.size() < 2) {
            for (const auto &f : std::as_const(run))
                out.append(f);
        } else {
            out.append(foldedRun(run, modules));
        }
        run = QJsonArray();
    };
    for (qsizetype i = 0; i < frames.size(); ++i) {
        const QJsonObject frame = frames.at(i).toObject();
        const bool top = i < kept.first || i == kept.called;
        const bool bottom = whole && i == frames.size() - 1;
        const bool keep = top || bottom || !isLibrary(frame);
        if (keep) {
            flush();
            out.append(frame);
        } else {
            run.append(frame);
        }
    }
    flush();
    return out;
}

} // namespace

QJsonArray foldLibraryFrames(const QJsonArray &frames, const QJsonArray &modules, TopFrames top)
{
    const KeptAtTop kept = top == TopFrames::WhereAndCalled ? keptAbove(frames, modules)
                                                            : KeptAtTop{ kTopFramesKept, -1 };
    return foldFrames(frames, modules, kept, true);
}

namespace {

/// @brief Where a frame is, to compare two stacks: its module (-1 if none), and its offset
///        there or its address.
using FramePlace = std::pair<int, qint64>;

/// @brief The place of each of @p frames.
QList<FramePlace> placesOf(const QJsonArray &frames)
{
    QList<FramePlace> places;
    places.reserve(frames.size());
    for (const auto &v : frames) {
        const QJsonObject frame = v.toObject();
        places.append(
                frame.contains(QStringLiteral("module"))
                        ? FramePlace{ frame.value(QStringLiteral("module")).toInt(),
                                      frame.value(QStringLiteral("offset")).toInteger() }
                        : FramePlace{ -1,
                                      static_cast<qint64>(frame.value(QStringLiteral("address"))
                                                                  .toString()
                                                                  .toULongLong(nullptr, 16)) });
    }
    return places;
}

/// @brief A run of frames: where it starts, and how many.
struct FrameRun
{
    qsizetype first = 0; ///< Index of its first frame.
    qsizetype firstBefore = 0; ///< Index of its first frame in the stack before.
    qsizetype count = 0; ///< How many; 0 for none.
};

/// @brief The first run of @p frames, of two or more, that is also in @p before and reaches
///        the bottom of either.
FrameRun sharedRun(const QList<FramePlace> &frames, const QList<FramePlace> &before)
{
    for (qsizetype i = 0; i + 1 < frames.size(); ++i) {
        for (qsizetype j = 0; j + 1 < before.size(); ++j) {
            const qsizetype count = qMin(frames.size() - i, before.size() - j);
            if (std::equal(frames.cbegin() + i, frames.cbegin() + i + count, before.cbegin() + j))
                return { i, j, count };
        }
    }
    return { };
}

/// @brief The frames of @p frames from @p first on, @p count of them.
QJsonArray someFrames(const QJsonArray &frames, qsizetype first, qsizetype count)
{
    QJsonArray some;
    for (qsizetype i = first; i < first + count; ++i)
        some.append(frames.at(i));
    return some;
}

} // namespace

QJsonArray foldSharedFrames(const QJsonArray &frames, const QJsonArray &before,
                            const QJsonArray &modules)
{
    const FrameRun shared = sharedRun(placesOf(frames), placesOf(before));
    if (shared.count == 0)
        return foldLibraryFrames(frames, modules, TopFrames::WhereAndCalled);
    QJsonArray out = foldFrames(someFrames(frames, 0, shared.first), modules,
                                keptAbove(frames, modules), false);
    out.append(QJsonObject{ { QStringLiteral("folded"), shared.count },
                            { QStringLiteral("asBefore"), true } });
    // Below it only when the stack before was cut higher up than this one.
    const qsizetype rest = shared.first + shared.count;
    for (const auto &frame :
         foldFrames(someFrames(frames, rest, frames.size() - rest), modules, { }, true))
        out.append(frame);
    return out;
}

QJsonArray withFramesBelow(QJsonArray frames, const QJsonArray &before)
{
    const FrameRun shared = sharedRun(placesOf(frames), placesOf(before));
    if (shared.count > 0) {
        // Nothing to add unless the run ends at the bottom of frames.
        for (qsizetype i = shared.firstBefore + shared.count; i < before.size(); ++i)
            frames.append(before.at(i));
    }
    return frames;
}

namespace {

/// @brief Whether frame @p name may sit above a thread's idle wait: C (no "::"), a sanitizer's
///        runtime, or Qt's own waiting.
bool waitingFrame(const QString &name)
{
    return !name.contains(QLatin1String("::")) || isSanitizerFunction(name)
            || name.startsWith(QLatin1String("QEventDispatcher"))
            || name.startsWith(QLatin1String("QWaitCondition"))
            || name.startsWith(QLatin1String("QtLinuxFutex"))
            || name.startsWith(QLatin1String("QDeadlineTimer"));
}

/// @brief "name (thread id)" for a thread of formatThreads().
QString threadLabel(const QJsonObject &thread)
{
    const QString name = thread.value(QStringLiteral("name")).toString();
    const qint64 id = thread.value(QStringLiteral("id")).toInteger();
    return name.isEmpty() ? QStringLiteral("thread %1").arg(id)
                          : QStringLiteral("%1 (thread %2)").arg(name).arg(id);
}

/// @brief Adds @p thread's name, or its id if it has none, to those that @p names has under
///        @p key.
void addName(QMap<QString, QStringList> &names, const QString &key, const QJsonObject &thread)
{
    const QString name = thread.value(QStringLiteral("name")).toString();
    auto list = names.find(key);
    if (list == names.end())
        list = names.insert(key, { });
    list->append(name.isEmpty() ? threadLabel(thread) : name);
}

/// @brief @p names with neighbours folded: the same name as "name (12 threads)", and names
///        numbered one after the other as "name-0 to name-11".
QString foldedNames(const QStringList &names)
{
    // A name's number at its end, and where it begins; -1 without one.
    const auto numbered = [](const QString &name) {
        qsizetype at = name.size();
        while (at > 0 && name.at(at - 1).isDigit())
            --at;
        bool ok = false;
        const int number = name.mid(at).toInt(&ok);
        return std::pair(at, ok && at > 0 ? number : -1);
    };
    QStringList out;
    for (qsizetype first = 0; first < names.size();) {
        const QString &name = names.at(first);
        const auto [at, number] = numbered(name);
        qsizetype same = first + 1;
        while (same < names.size() && names.at(same) == name)
            ++same;
        qsizetype run = first + 1;
        while (number >= 0 && run < names.size()
               && names.at(run) == name.left(at) + QString::number(number + run - first)) {
            ++run;
        }
        if (same - first > 1) {
            out << QStringLiteral("%1 (%2 threads)").arg(name).arg(same - first);
        } else if (run - first > 2) {
            out << QStringLiteral("%1 to %2").arg(name, names.at(run - 1));
        } else {
            out << name;
            run = first + 1;
        }
        first = std::max(same, run);
    }
    return out.join(QStringLiteral(", "));
}

} // namespace

QString idleIn(const QJsonArray &frames)
{
    for (qsizetype i = 0; i < frames.size(); ++i) {
        const QString name = frames.at(i).toObject().value(QStringLiteral("name")).toString();
        // QEventDispatcherUNIX, QEventDispatcherGlib, QEventDispatcherWin32, and on macOS
        // QEventDispatcherCoreFoundation, or QCocoaEventDispatcher on a GUI main thread.
        const bool loop = name.contains(QLatin1String("EventDispatcher"))
                && name.contains(QLatin1String("::processEvents"));
        const bool pool = name.startsWith(QLatin1String("QThreadPoolThread::run"));
        if (!loop && !pool)
            continue;
        for (qsizetype j = 0; j < i; ++j) {
            if (!waitingFrame(frames.at(j).toObject().value(QStringLiteral("name")).toString()))
                return { };
        }
        return loop ? QStringLiteral("event loop") : QStringLiteral("thread pool");
    }
    // Only C frames, every one named, none of C++: a thread of the system's own (a macOS
    // work queue, say), not the application's. An unnamed frame (Qt's on Windows without its
    // PDBs) could be anything.
    const bool allC =
            !frames.isEmpty() && std::all_of(frames.begin(), frames.end(), [](const auto &f) {
                const QString name = f.toObject().value(QStringLiteral("name")).toString();
                return !name.isEmpty() && !name.contains(QLatin1String("::"));
            });
    return allC ? QStringLiteral("system") : QString();
}

namespace {

/// @brief Whether @p name, a frame's function, is a call that blocks until something happens:
///        a wait for a condition, a lock, a file descriptor, a message or a timer.
bool blockingCall(const QString &name)
{
    static const QStringList qt{ QStringLiteral("QWaitCondition::"), QStringLiteral("QSemaphore::"),
                                 QStringLiteral("QtLinuxFutex::"),
                                 QStringLiteral("QBasicMutex::lockInternal"),
                                 QStringLiteral("QEventDispatcher") };
    static const QStringList system{
        // POSIX and Linux
        QStringLiteral("poll"), QStringLiteral("ppoll"), QStringLiteral("__poll"),
        QStringLiteral("select"), QStringLiteral("pselect"), QStringLiteral("epoll_wait"),
        QStringLiteral("epoll_pwait"), QStringLiteral("pthread_cond_wait"),
        QStringLiteral("pthread_cond_timedwait"), QStringLiteral("pthread_cond_clockwait"),
        QStringLiteral("sem_wait"), QStringLiteral("sem_timedwait"), QStringLiteral("syscall"),
        QStringLiteral("nanosleep"), QStringLiteral("clock_nanosleep"), QStringLiteral("read"),
        QStringLiteral("recv"), QStringLiteral("recvmsg"), QStringLiteral("accept"),
        QStringLiteral("accept4"),
        // macOS
        QStringLiteral("__psynch_cvwait"), QStringLiteral("__psynch_mutexwait"),
        QStringLiteral("__semwait_signal"), QStringLiteral("__select"), QStringLiteral("kevent"),
        QStringLiteral("kevent64"), QStringLiteral("mach_msg"), QStringLiteral("mach_msg_trap"),
        QStringLiteral("mach_msg2_trap"), QStringLiteral("mach_msg_overwrite"),
        // Windows
        QStringLiteral("WaitForSingleObject"), QStringLiteral("WaitForSingleObjectEx"),
        QStringLiteral("WaitForMultipleObjects"), QStringLiteral("WaitForMultipleObjectsEx"),
        QStringLiteral("MsgWaitForMultipleObjectsEx"), QStringLiteral("SleepConditionVariableSRW"),
        QStringLiteral("SleepConditionVariableCS"), QStringLiteral("SleepEx"),
        QStringLiteral("GetQueuedCompletionStatus"), QStringLiteral("GetQueuedCompletionStatusEx"),
        QStringLiteral("NtWaitForSingleObject"), QStringLiteral("NtWaitForMultipleObjects"),
        QStringLiteral("NtWaitForAlertByThreadId"), QStringLiteral("NtRemoveIoCompletion"),
        QStringLiteral("NtDelayExecution")
    };
    return system.contains(name)
            || std::any_of(qt.begin(), qt.end(),
                           [&name](const QString &prefix) { return name.startsWith(prefix); });
}

} // namespace

bool waitsInLibraries(const QJsonArray &frames, const QJsonArray &modules)
{
    const auto named = std::find_if(frames.begin(), frames.end(), [](const auto &f) {
        return !f.toObject().value(QStringLiteral("name")).toString().isEmpty();
    });
    if (named == frames.end()
        || !blockingCall((*named).toObject().value(QStringLiteral("name")).toString())) {
        return false;
    }
    // A frame of the application's own code, or in no module known, may hold what the main
    // thread waits for: such a thread keeps its frames. Qt's and Sonde's code linked into the
    // application is told by its name, as when library frames are folded.
    return std::all_of(frames.begin(), frames.end(), [&modules](const auto &f) {
        const QJsonValue index = f.toObject().value(QStringLiteral("module"));
        if (!index.isDouble() || index.toInt() < 0 || index.toInt() >= modules.size())
            return false;
        const QJsonObject module = modules.at(index.toInt()).toObject();
        return isLibraryFrame(f.toObject(), module) || isQtPlugin(module);
    });
}

QString whereIn(const QJsonArray &frames, const QJsonArray &modules)
{
    QString top;
    for (const auto &v : frames) {
        const QJsonObject frame = v.toObject();
        if (frame.value(QStringLiteral("name")).toString().isEmpty())
            continue;
        const int index = frame.value(QStringLiteral("module")).toInt(-1);
        const QJsonObject module =
                index >= 0 && index < modules.size() ? modules.at(index).toObject() : QJsonObject();
        if (!module.isEmpty() && !isLibraryFrame(frame, module) && !isQtPlugin(module))
            return frameLine(frame, modules);
        if (top.isEmpty())
            top = frameLine(frame, modules);
    }
    return top;
}

QJsonArray withoutIdleFrames(const QJsonArray &threads)
{
    QJsonArray out;
    for (const auto &v : threads) {
        QJsonObject thread = v.toObject();
        if (thread.contains(QStringLiteral("idle")))
            thread.remove(QStringLiteral("frames"));
        out.append(thread);
    }
    return out;
}

SampleKind sampleKind(const QJsonArray &frames)
{
    const QString idle = idleIn(frames);
    if (idle == QLatin1String("event loop") || idle == QLatin1String("thread pool"))
        return SampleKind::Waiting;
    // A named C++ function that isn't a wait: the thread was running code, or blocked in
    // it. Without one (unnamed frames, or C and Objective-C only), there's no telling.
    const bool code = std::any_of(frames.begin(), frames.end(), [](const auto &f) {
        const QString name = f.toObject().value(QStringLiteral("name")).toString();
        return name.contains(QLatin1String("::")) && !waitingFrame(name);
    });
    return code ? SampleKind::Busy : SampleKind::Unknown;
}

QString formatThreads(const QJsonArray &threads, const QJsonArray &modules, int topFrames)
{
    QStringList lines;
    QMap<QString, QStringList> idle; // by what they are idle in
    QMap<QString, QStringList> notSampled; // by why
    for (const auto &v : threads) {
        const QJsonObject thread = v.toObject();
        if (thread.contains(QStringLiteral("notSampled"))) {
            const QString why = thread.value(QStringLiteral("notSampled")).toString();
            addName(notSampled, why, thread);
            continue;
        }
        if (const QString in = thread.value(QStringLiteral("idle")).toString(); !in.isEmpty()) {
            addName(idle, in, thread);
            continue;
        }
        lines << QStringLiteral("  %1:").arg(threadLabel(thread));
        const QJsonArray frames = thread.value(QStringLiteral("frames")).toArray();
        const qsizetype shown = qMin<qsizetype>(frames.size(), topFrames);
        for (qsizetype i = 0; i < shown; ++i)
            lines << QStringLiteral("    ") + frameLine(frames.at(i).toObject(), modules);
        if (frames.size() > shown) {
            lines << QStringLiteral("    ... %1 more frame(s), down to %2")
                             .arg(frames.size() - shown)
                             .arg(frameLine(frames.last().toObject(), modules));
        }
    }
    for (auto it = idle.cbegin(); it != idle.cend(); ++it) {
        QString where = QStringLiteral("of the system's own");
        QString names = it.value().join(QStringLiteral(", "));
        if (it.key() == QLatin1String("event loop")) {
            where = QStringLiteral("idle in their event loop");
        } else if (it.key() == QLatin1String("thread pool")) {
            where = QStringLiteral("idle in a thread pool");
        } else if (it.key() == QLatin1String("waiting")) {
            where = QStringLiteral("waiting in Qt's or the system's code, none in the "
                                   "application's");
            names = foldedNames(it.value());
        }
        lines << QStringLiteral("  %1 thread(s) %2: %3").arg(it.value().size()).arg(where, names);
    }
    for (auto it = notSampled.cbegin(); it != notSampled.cend(); ++it) {
        lines << QStringLiteral("  %1 thread(s) not sampled, as %2: %3")
                         .arg(it.value().size())
                         .arg(it.key(), foldedNames(it.value()));
    }
    return lines.join(QLatin1Char('\n'));
}

QString formatSamples(const QJsonArray &samples, const QJsonArray &modules, int topFrames)
{
    QStringList lines;
    QJsonArray previousKeys;
    QStringList sameAs; // times of samples identical to the last one shown
    const auto flushSame = [&] {
        if (sameAs.isEmpty())
            return;
        lines << QStringLiteral("  at %1: the same").arg(sameAs.join(QStringLiteral(", at ")));
        sameAs.clear();
    };
    for (const auto &v : samples) {
        const QJsonObject sample = v.toObject();
        QString at = QStringLiteral("%1 ms").arg(sample.value(QStringLiteral("atMs")).toInteger());
        if (const int repeats = sample.value(QStringLiteral("repeats")).toInt(1); repeats > 1) {
            // One entry for samples that were all the same (design 0085).
            at = QStringLiteral("%1-%2 ms (%3 samples)")
                         .arg(sample.value(QStringLiteral("atMs")).toInteger())
                         .arg(sample.value(QStringLiteral("lastAtMs")).toInteger())
                         .arg(repeats);
        }
        const QJsonArray frames = sample.value(QStringLiteral("frames")).toArray();
        const QJsonArray keys = frameKeys(frames);
        if (!lines.isEmpty() && keys == previousKeys) {
            sameAs << at;
            continue;
        }
        flushSame();
        previousKeys = keys;
        if (sample.contains(QStringLiteral("idle"))) {
            lines << QStringLiteral("  at %1: waiting in the %2")
                             .arg(at, sample.value(QStringLiteral("idle")).toString());
            continue;
        }
        // An event's stack has no time of its own: it is the event's (design 0150).
        if (sample.contains(QStringLiteral("atMs")))
            lines << QStringLiteral("  at %1:").arg(at);
        const qsizetype shown = qMin<qsizetype>(frames.size(), topFrames);
        for (qsizetype i = 0; i < shown; ++i)
            lines << QStringLiteral("    ") + frameLine(frames.at(i).toObject(), modules);
        if (frames.size() > shown) {
            const QJsonObject bottom = frames.last().toObject();
            if (!bottom.contains(QStringLiteral("asBefore"))) {
                lines << QStringLiteral("    ... %1 more frame(s), down to %2")
                                 .arg(frames.size() - shown)
                                 .arg(frameLine(bottom, modules));
                continue;
            }
            if (frames.size() - shown > 1)
                lines << QStringLiteral("    ... %1 more frame(s)").arg(frames.size() - shown - 1);
            lines << QStringLiteral("    ") + frameLine(bottom, modules);
        }
    }
    flushSame();
    return lines.join(QLatin1Char('\n'));
}

} // namespace Sonde::Detail
