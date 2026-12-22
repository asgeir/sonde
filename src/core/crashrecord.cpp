/// @file crashrecord.cpp
/// @brief Private: Sonde::Detail::CrashRecord, a fatal signal written down beside the local
///        socket (design 0139).

#include "crashrecord_p.h"

#include "crashreport_p.h"
#include "stackcapture_p.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QFile>
#include <QtCore/QMetaObject>
#include <QtCore/QMutex>
#include <QtCore/QStringList>

#include <array>
#include <atomic>
#include <cstring>

#if defined(Q_OS_LINUX) || defined(Q_OS_MACOS)
#  include <cerrno>
#  include <csignal>
#  include <ctime>
#  include <fcntl.h>
#  include <pthread.h>
#  include <unistd.h>
#endif
#if defined(Q_OS_LINUX)
#  include <csetjmp>
#  include <sys/syscall.h>
#elif defined(Q_OS_MACOS)
#  include <dlfcn.h>
#  include <mach-o/dyld.h>
#endif

// The handler runs in a crashed process: it allocates nothing, takes no lock and calls only
// async-signal-safe functions; it is not instrumented by a sanitizer.
#if defined(__clang__) || defined(__GNUC__)
#  define SONDE_NOT_INSTRUMENTED __attribute__((no_sanitize("address", "thread", "undefined")))
#else
#  define SONDE_NOT_INSTRUMENTED
#endif

namespace Sonde::Detail::CrashRecord {

#if defined(Q_OS_LINUX) || defined(Q_OS_MACOS)

// NOLINTBEGIN(cppcoreguidelines-avoid-non-const-global-variables, cppcoreguidelines-pro-bounds-constant-array-index, cppcoreguidelines-pro-type-reinterpret-cast, cppcoreguidelines-pro-type-union-access, cppcoreguidelines-pro-bounds-pointer-arithmetic, cppcoreguidelines-pro-type-vararg, cppcoreguidelines-pro-bounds-avoid-unchecked-container-access, performance-no-int-to-ptr)
namespace {

/// @brief The fatal signals recorded.
constexpr std::array<int, 5> kSignals = { SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT };

/// @brief The handlers install() replaced, by the index of their signal in kSignals.
std::array<struct sigaction, kSignals.size()> g_previous{ };
/// @brief Two buffers for the record's path, NUL-terminated: one the handler reads, one to
///        write the next path in.
std::array<std::array<char, 1024>, 2> g_paths{ };
/// @brief The one of g_paths in use; nullptr while nothing is recorded.
std::atomic<const char *> g_path{ nullptr };
/// @brief The thread writing the record, as pthread_self(); 0 if none has.
std::atomic<quintptr> g_writer{ 0 };
/// @brief Whether the signal of each index in kSignals was handed to the handler before.
std::array<std::atomic<bool>, kSignals.size()> g_handedOn{ };
/// @brief Whether it has written it.
std::atomic<bool> g_written{ false };
/// @brief The sockets listened on, the recorded one first, and whether the handlers are
///        installed: guarded by installMutex(), and not read by the handler.
struct Installation
{
    QStringList sockets; ///< Each as install() was given it.
    bool installed = false; ///< Whether the handlers are installed.
};
Installation g_installation; // NOLINT(bugprone-throwing-static-initialization): empty

/// @brief Guards g_installation, and installing and removing the handlers, which happen on
///        the thread of the transports and on the main thread.
QMutex &installMutex()
{
    static QMutex mutex;
    return mutex;
}

#  if defined(Q_OS_MACOS)
/// @brief A loaded image, as dyld told of it: where its header is, and its path.
struct Image
{
    std::atomic<quintptr> base{ 0 }; ///< Its Mach-O header, set last; 0 once unloaded.
    std::atomic<const char *> path{ nullptr }; ///< Its path: a copy, never freed.
};
/// @brief The most images recorded; more are left out of the record.
constexpr int kMaxImages = 4096;
std::array<Image, kMaxImages> g_images{ };
std::atomic<int> g_imageCount{ 0 };

/// @brief dyld's callback for each image, those loaded already and each one loaded later.
void addImage(const mach_header *header, intptr_t /*slide*/)
{
    Dl_info info{ };
    if (dladdr(header, &info) == 0 || info.dli_fname == nullptr)
        return;
    // dyld makes these calls one at a time. An unloaded image's place is used again.
    int i = 0;
    const int count = g_imageCount.load();
    while (i < count && g_images[static_cast<std::size_t>(i)].base.load() != 0)
        ++i;
    if (i >= kMaxImages)
        return;
    Image &image = g_images[static_cast<std::size_t>(i)];
    // A copy: dyld's own string goes with the image. The place's old one isn't freed, since
    // the handler may be reading it.
    image.path.store(strdup(info.dli_fname));
    image.base.store(reinterpret_cast<quintptr>(header));
    if (i == count)
        g_imageCount.store(i + 1);
}

/// @brief dyld's callback for an image it unloads.
void removeImage(const mach_header *header, intptr_t /*slide*/)
{
    const int count = g_imageCount.load();
    for (int i = 0; i < count; ++i) {
        Image &image = g_images[static_cast<std::size_t>(i)];
        if (image.base.load() == reinterpret_cast<quintptr>(header))
            image.base.store(0);
    }
}
#  endif

/// @brief Text written to a file descriptor through a small buffer, with no allocation.
class Writer
{
public:
    /// @brief Writes to @p fd.
    explicit Writer(int fd) : m_fd(fd) { }
    Writer(const Writer &) = delete; ///< Not copyable.
    Writer &operator=(const Writer &) = delete; ///< Not copyable.
    Writer(Writer &&) = delete; ///< Not movable.
    Writer &operator=(Writer &&) = delete; ///< Not movable.
    /// @brief Writes what is left.
    ~Writer() { flush(); }

    /// @brief Adds @p text.
    SONDE_NOT_INSTRUMENTED Writer &text(const char *text)
    {
        for (; *text != '\0'; ++text)
            put(*text);
        return *this;
    }
    /// @brief Adds @p value in decimal.
    SONDE_NOT_INSTRUMENTED Writer &number(qint64 value)
    {
        if (value < 0) {
            put('-');
            value = -value;
        }
        std::array<char, 24> digits{ };
        int n = 0;
        do {
            digits[static_cast<std::size_t>(n++)] = static_cast<char>('0' + value % 10);
            value /= 10;
        } while (value != 0);
        while (n > 0)
            put(digits[static_cast<std::size_t>(--n)]);
        return *this;
    }
    /// @brief Adds @p value as 0x and lower-case hex digits.
    SONDE_NOT_INSTRUMENTED Writer &hex(quintptr value)
    {
        put('0');
        put('x');
        std::array<char, 2 * sizeof(quintptr)> digits{ };
        int n = 0;
        do {
            digits[static_cast<std::size_t>(n++)] = "0123456789abcdef"[value % 16];
            value /= 16;
        } while (value != 0);
        while (n > 0)
            put(digits[static_cast<std::size_t>(--n)]);
        return *this;
    }
    /// @brief Writes @p size bytes of @p data as they are.
    SONDE_NOT_INSTRUMENTED void raw(const char *data, std::size_t size)
    {
        flush();
        writeAll(data, size);
    }
    /// @brief Writes what is buffered.
    SONDE_NOT_INSTRUMENTED void flush()
    {
        const std::size_t size = m_used;
        m_used = 0;
        writeAll(m_buffer.data(), size);
    }

private:
    /// @brief Writes @p size bytes of @p data, as far as the file takes them.
    SONDE_NOT_INSTRUMENTED void writeAll(const char *data, std::size_t size) const
    {
        while (size > 0) {
            const ssize_t n = ::write(m_fd, data, size);
            if (n <= 0)
                return;
            data += n;
            size -= static_cast<std::size_t>(n);
        }
    }
    /// @brief Adds one character.
    SONDE_NOT_INSTRUMENTED void put(char c)
    {
        if (m_used == m_buffer.size())
            flush();
        m_buffer[m_used++] = c;
    }

    int m_fd; ///< Where it writes.
    std::array<char, 512> m_buffer{ }; ///< What isn't written yet.
    std::size_t m_used = 0; ///< How much of m_buffer is used.
};

/// @brief This thread, as a number that isn't 0.
SONDE_NOT_INSTRUMENTED quintptr thisThread()
{
#  if defined(Q_OS_MACOS)
    return reinterpret_cast<quintptr>(pthread_self());
#  else
    return static_cast<quintptr>(pthread_self());
#  endif
}

/// @brief The crashed thread's stack: static, as the handler may run on a small stack.
RawStack g_stack;
#  if defined(Q_OS_LINUX)
/// @brief What is copied of /proc/self/maps at a time: static, for the same reason.
std::array<char, 4096> g_chunk{ };
#  endif

#  if defined(Q_OS_LINUX)
/// @brief How long unwinding may take before it is given up, in seconds.
constexpr int kUnwindSeconds = 2;
/// @brief The thread that unwinds, as thisThread(); 0 if none does. A fatal signal in it
///        meanwhile is the unwinder's, or the time limit's, and gives the unwinding up.
std::atomic<quintptr> g_unwinder{ 0 };
/// @brief Where giving up goes on.
sigjmp_buf g_giveUp;

/// @brief Starts the time limit: a SIGSEGV to this thread in kUnwindSeconds, which
///        onFatalSignal() takes as giving up. By system calls, which are safe in a handler:
///        timer_create() isn't said to be.
/// @return Whether there is one, as @p timer.
// NOLINTNEXTLINE(misc-const-correctness): the system call writes it
SONDE_NOT_INSTRUMENTED bool startTimeLimit(int *timer)
{
    struct sigevent event = { };
    event.sigev_notify = SIGEV_THREAD_ID;
    event.sigev_signo = SIGSEGV;
#    if defined(sigev_notify_thread_id)
    event.sigev_notify_thread_id = static_cast<pid_t>(syscall(SYS_gettid));
#    else
    event._sigev_un._tid = static_cast<pid_t>(syscall(SYS_gettid));
#    endif
    if (syscall(SYS_timer_create, CLOCK_MONOTONIC, &event, timer) != 0)
        return false;
    struct itimerspec limit = { };
    limit.it_value.tv_sec = kUnwindSeconds;
    syscall(SYS_timer_settime, *timer, 0, &limit, nullptr);
    return true;
}

/// @brief Unwinds the thread stopped at @p context into g_stack. The unwinder (libgcc's)
///        isn't safe in a signal handler: on a broken stack it may fault, and it may wait for
///        a lock the crashed thread holds. Either gives it up (the review of 1.21.0).
/// @return Whether it came to an end.
SONDE_NOT_INSTRUMENTED bool unwindGuarded(const void *context)
{
    // Not blocked meanwhile, or the kernel would end the process at the unwinder's fault,
    // before the application's own handler. sigsetjmp() saves the mask as it was.
    volatile int timer = 0;
    volatile bool limited = false;
    volatile bool done = false;
    // NOLINTNEXTLINE(cert-err52-cpp, modernize-avoid-setjmp-longjmp): only C is jumped over
    if (sigsetjmp(g_giveUp, 1) == 0) {
        g_unwinder.store(thisThread());
        int id = 0;
        limited = startTimeLimit(&id);
        timer = id;
        sigset_t fatal = { };
        sigemptyset(&fatal);
        for (const int sig : kSignals)
            sigaddset(&fatal, sig);
        sigset_t before = { };
        pthread_sigmask(SIG_UNBLOCK, &fatal, &before);
        StackCapture::crashStack(context, g_stack);
        done = true; // the time limit may still come, until the timer is gone
        if (limited)
            syscall(SYS_timer_delete, static_cast<int>(timer));
        limited = false;
        pthread_sigmask(SIG_SETMASK, &before, nullptr);
    } else if (limited) {
        syscall(SYS_timer_delete, static_cast<int>(timer));
    }
    g_unwinder.store(0);
    return done;
}
#  endif

/// @brief Writes the record of signal @p sig, which stopped the thread at @p context.
SONDE_NOT_INSTRUMENTED void writeRecord(const char *path, int sig, const void *context)
{
    // The name can be guessed, and the directory may be shared: never through a link, nor
    // into a file or a pipe that someone else made.
    ::unlink(path);
    const int fd =
            ::open(path, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC, 0600);
    if (fd < 0)
        return;
    {
        Writer out(fd);
        out.text(CrashReport::kHeader).text("\npid ").number(getpid());
#  if defined(Q_OS_LINUX)
        out.text("\nthread ").number(static_cast<qint64>(syscall(SYS_gettid)));
#  endif
        out.text("\nsignal ")
                .number(sig)
                .text("\ntime ")
                .number(static_cast<qint64>(time(nullptr)));
#  if defined(Q_OS_LINUX)
        // All that is safe to write first: where it crashed, and the process's mappings, which
        // say which module each frame is in.
        out.text("\nat ").hex(StackCapture::crashAddress(context)).text("\nmaps\n");
        out.flush();
        const int maps = ::open("/proc/self/maps", O_RDONLY | O_CLOEXEC);
        if (maps >= 0) {
            for (ssize_t n = 0; (n = ::read(maps, g_chunk.data(), g_chunk.size())) > 0;)
                out.raw(g_chunk.data(), static_cast<std::size_t>(n));
            ::close(maps);
        }
        if (unwindGuarded(context)) {
            for (int i = 0; i < g_stack.count; ++i)
                out.text("frame ").hex(g_stack.pcs[static_cast<std::size_t>(i)]).text("\n");
        } else {
            out.text("gaveup 1\n");
        }
#  else
        StackCapture::crashStack(context, g_stack);
        for (int i = 0; i < g_stack.count; ++i) {
            out.text(i == g_stack.linkRegisterIndex ? "\nlr " : "\nframe ")
                    .hex(g_stack.pcs[static_cast<std::size_t>(i)]);
        }
        const int images = g_imageCount.load();
        for (int i = 0; i < images; ++i) {
            const Image &image = g_images[static_cast<std::size_t>(i)];
            const quintptr base = image.base.load();
            const char *imagePath = image.path.load();
            if (base != 0 && imagePath != nullptr)
                out.text("\nimage ").hex(base).text(" ").text(imagePath);
        }
        out.text("\n");
#  endif
    }
    ::close(fd);
}

/// @brief Whether @p action's handler takes a siginfo_t (SA_SIGINFO).
SONDE_NOT_INSTRUMENTED bool takesInfo(const struct sigaction &action)
{
    return (static_cast<unsigned>(action.sa_flags) & static_cast<unsigned>(SA_SIGINFO)) != 0;
}

/// @brief Whether @p action has @p flag, an SA_* constant: int or unsigned, by platform.
template <typename Flag>
SONDE_NOT_INSTRUMENTED bool hasFlag(const struct sigaction &action, Flag flag)
{
    return (static_cast<unsigned>(action.sa_flags) & static_cast<unsigned>(flag)) != 0;
}

/// @brief Whether @p action calls a function: a default or ignoring action may have
///        SA_SIGINFO too, and then no sa_sigaction to call.
SONDE_NOT_INSTRUMENTED bool callsHandler(const struct sigaction &action)
{
    return action.sa_handler != SIG_DFL && action.sa_handler != SIG_IGN;
}

/// @brief Puts back the default action of @p sig, without flags: ThreadSanitizer's
///        sigaction() takes a default action with SA_SIGINFO for a handler, and the fault then
///        repeats for ever.
SONDE_NOT_INSTRUMENTED void restoreDefault(int sig)
{
    struct sigaction defaults = { };
    defaults.sa_handler = SIG_DFL;
    sigemptyset(&defaults.sa_mask);
    sigaction(sig, &defaults, nullptr);
}

/// @brief The index of @p sig in kSignals, or -1.
SONDE_NOT_INSTRUMENTED int indexOf(int sig)
{
    for (std::size_t i = 0; i < kSignals.size(); ++i) {
        if (kSignals[i] == sig)
            return static_cast<int>(i);
    }
    return -1;
}

/// @brief Records signal @p sig, once: a thread that crashes while another writes waits for
///        it, up to three seconds, or ending the process would cut the record short.
/// @return The record's path if this call wrote it, else nullptr.
SONDE_NOT_INSTRUMENTED const char *recordOnce(int sig, const void *context)
{
    const char *path = g_path.load();
    if (path == nullptr)
        return nullptr;
    const auto self = thisThread();
    // Up to three seconds: longer than unwinding may take.
    for (int i = 0; i < 300; ++i) {
        quintptr writer = 0;
        if (g_writer.compare_exchange_strong(writer, self)) {
            writeRecord(path, sig, context);
            g_written.store(true);
            return path;
        }
        if (writer == self || g_written.load())
            break; // this thread crashed again in the handler, or the record is there
        // If the other's fault is repaired, its record goes, and this one is written.
        const timespec wait{ 0, 10'000'000 };
        nanosleep(&wait, nullptr);
    }
    return nullptr;
}

/// @brief Removes the record at @p path, which this thread wrote: the application goes on.
SONDE_NOT_INSTRUMENTED void forgetRecord(const char *path)
{
    ::unlink(path);
    g_written.store(false);
    g_writer.store(0);
}

/// @brief Whether the thread faulted, so that returning runs the instruction again; else the
///        signal was sent: kill(), raise() or abort().
SONDE_NOT_INSTRUMENTED bool isFault(int sig, const siginfo_t *info)
{
    // Linux gives sent signals a code of 0 or less; macOS, 0 or SI_USER and up.
    return sig != SIGABRT && info != nullptr && info->si_code > 0 && info->si_code < 0x10000;
}

/// @brief Sonde's handler: writes the record, then lets happen what would have without it.
///
/// The handler or action there before is put back first, for good: an application that
/// handles its own faults (a language runtime does) pays for one record, not one each. Its
/// handler is called with the same arguments. If that returns with itself still in place, it
/// has dealt with the fault, and the application goes on: the record is removed. If it put
/// back the default action, or that was there before, the process ends, by the instruction
/// run again, with the fault's own siginfo, or by the signal sent again.
// NOLINTNEXTLINE(misc-const-correctness): sa_sigaction's type
SONDE_NOT_INSTRUMENTED void onFatalSignal(int sig, siginfo_t *info, void *context)
{
#  if defined(Q_OS_LINUX)
    if (g_unwinder.load() == thisThread())
        siglongjmp(g_giveUp, 1); // NOLINT(cert-err52-cpp, modernize-avoid-setjmp-longjmp)
#  endif
    const int savedErrno = errno;
    const char *record = recordOnce(sig, context);
    const int i = indexOf(sig);
    if (i < 0) {
        errno = savedErrno;
        return;
    }
    std::atomic<bool> &handedOn = g_handedOn[static_cast<std::size_t>(i)];
    if (record == nullptr && handedOn.load() && g_writer.load() == thisThread()) {
        // The handler before called this one back, as one installed over an earlier Sonde's
        // does: only the default action is left.
        restoreDefault(sig);
        (void)raise(sig);
        errno = savedErrno;
        return;
    }
    handedOn.store(true);
    const struct sigaction &previous = g_previous[static_cast<std::size_t>(i)];
    if (previous.sa_handler == SIG_DFL) {
        restoreDefault(sig);
    } else {
        sigaction(sig, &previous, nullptr);
    }
    errno = savedErrno;
    if (callsHandler(previous)) {
        // As the kernel would call it: once only, or with the signals it asked for blocked.
        if (hasFlag(previous, SA_RESETHAND))
            restoreDefault(sig);
        sigset_t before = { };
        pthread_sigmask(SIG_BLOCK, &previous.sa_mask, &before);
        if (hasFlag(previous, SA_NODEFER)) {
            sigset_t itself = { };
            sigemptyset(&itself);
            sigaddset(&itself, sig);
            pthread_sigmask(SIG_UNBLOCK, &itself, nullptr);
        }
        if (takesInfo(previous)) {
            previous.sa_sigaction(sig, info, context);
        } else {
            previous.sa_handler(sig);
        }
        const int afterErrno = errno;
        pthread_sigmask(SIG_SETMASK, &before, nullptr);
        struct sigaction now = { };
        const bool stays = sigaction(sig, nullptr, &now) == 0 && now.sa_handler != SIG_DFL;
        // abort() ends the process even if its handler returns.
        if (stays && sig != SIGABRT && record != nullptr)
            forgetRecord(record);
        handedOn.store(false);
        errno = afterErrno;
        return;
    }
    if (previous.sa_handler == SIG_IGN && !isFault(sig, info) && sig != SIGABRT) {
        if (record != nullptr)
            forgetRecord(record);
        handedOn.store(false);
        errno = savedErrno;
        return;
    }
    // The default action: a fault happens again when this returns; a signal that was sent
    // has to be sent again. It is blocked until this returns.
    if (!isFault(sig, info))
        (void)raise(sig);
}

/// @brief Records beside @p socketPath from now on, if the path fits. With installMutex().
bool pointTo(const QString &socketPath)
{
    const QByteArray path = QFile::encodeName(CrashReport::path(socketPath));
    std::array<char, 1024> &buffer = g_path.load() == g_paths[0].data() ? g_paths[1] : g_paths[0];
    if (path.isEmpty() || path.size() >= static_cast<qsizetype>(buffer.size()))
        return false;
    std::memcpy(buffer.data(), path.constData(), static_cast<std::size_t>(path.size()));
    buffer[static_cast<std::size_t>(path.size())] = '\0';
    g_path.store(buffer.data());
    return true;
}

/// @brief Installs the handlers, on the event loop's turn after install() asked.
void installNow()
{
    const QMutexLocker lock(&installMutex());
    // Not if the server went before this turn.
    if (g_installation.installed || g_path.load() == nullptr)
        return;
    StackCapture::prepareCrashStack();
#  if defined(Q_OS_MACOS)
    // Once: dyld tells of every loaded image again for each registration, and has no way
    // to end one.
    static const bool registered = [] {
        _dyld_register_func_for_remove_image(removeImage);
        _dyld_register_func_for_add_image(addImage);
        return true;
    }();
    Q_UNUSED(registered);
#  endif
    struct sigaction sa = { };
    sa.sa_sigaction = onFatalSignal;
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
    sigemptyset(&sa.sa_mask);
    for (std::size_t i = 0; i < kSignals.size(); ++i) {
        // Read first: a signal may come between installing the handler and saving this.
        struct sigaction before = { };
        sigaction(kSignals[i], nullptr, &before);
        if (takesInfo(before) && before.sa_sigaction == onFatalSignal)
            continue; // still Sonde's, put back by a handler that was over it
#  if defined(Q_OS_MACOS)
        // macOS doesn't say whether a handler was installed for one signal only
        // (SA_RESETHAND). Put back without that, one that only logs would run for ever, on the
        // same fault: the application keeps the signals it handles.
        if (callsHandler(before))
            continue;
#  endif
        g_previous[i] = before;
        g_handedOn[i].store(false);
        sigaction(kSignals[i], &sa, nullptr);
    }
    g_installation.installed = true;
}

} // namespace

void install(const QString &socketPath)
{
    if (qEnvironmentVariable("SONDE_CRASH_RECORD") == QLatin1String("0"))
        return;
    const QMutexLocker lock(&installMutex());
    // The first socket's, while it listens; the others may take over from it.
    if (g_path.load() == nullptr && !pointTo(socketPath))
        return;
    g_installation.sockets << socketPath;
    if (g_installation.installed)
        return;
    // After the application's own start-up, which may install handlers of its own (KCrash):
    // Sonde's then runs first, and hands on to theirs.
    if (QCoreApplication *app = QCoreApplication::instance())
        QMetaObject::invokeMethod(app, [] { installNow(); }, Qt::QueuedConnection);
}

void uninstall(const QString &socketPath)
{
    const QMutexLocker lock(&installMutex());
    if (!g_installation.sockets.removeOne(socketPath))
        return;
    for (const QString &other : std::as_const(g_installation.sockets)) {
        if (pointTo(other))
            return; // a crash is recorded beside a socket that still listens
    }
    g_path.store(nullptr);
    if (!g_installation.installed)
        return;
    g_installation.installed = false;
    for (std::size_t i = 0; i < kSignals.size(); ++i) {
        struct sigaction current = { };
        // Only where Sonde's is still the one: what the application installed since stays.
        if (sigaction(kSignals[i], nullptr, &current) == 0 && takesInfo(current)
            && current.sa_sigaction == onFatalSignal) {
            sigaction(kSignals[i], &g_previous[i], nullptr);
        }
    }
}

// NOLINTEND(cppcoreguidelines-avoid-non-const-global-variables, cppcoreguidelines-pro-bounds-constant-array-index, cppcoreguidelines-pro-type-reinterpret-cast, cppcoreguidelines-pro-type-union-access, cppcoreguidelines-pro-bounds-pointer-arithmetic, cppcoreguidelines-pro-type-vararg, cppcoreguidelines-pro-bounds-avoid-unchecked-container-access, performance-no-int-to-ptr)

#else

void install(const QString & /*socketPath*/) { }

void uninstall(const QString & /*socketPath*/) { }

#endif

void forget(const QString &socketPath)
{
    const QString path = CrashReport::path(socketPath);
    if (!path.isEmpty() && LocalName::ownedHere(path))
        QFile::remove(path);
}

} // namespace Sonde::Detail::CrashRecord
