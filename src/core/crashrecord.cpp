/// @file crashrecord.cpp
/// @brief Private: Sonde::Detail::CrashRecord, a fatal signal written down beside the local
///        socket (design 0139).

#include "crashrecord_p.h"

#include "crashreport_p.h"
#include "stackcapture_p.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QFile>
#include <QtCore/QMetaObject>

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
/// @brief Where the record goes, NUL-terminated; empty until install() has run.
std::array<char, 1024> g_path{ };
/// @brief Whether the handlers are installed.
std::atomic<bool> g_installed{ false };
/// @brief Whether a thread is writing the record: a second crash only chains.
std::atomic<bool> g_writing{ false };

#  if defined(Q_OS_MACOS)
/// @brief A loaded image, as dyld told of it: where its header is, and its path.
struct Image
{
    std::atomic<quintptr> base{ 0 }; ///< Its Mach-O header, set last.
    const char *path = nullptr; ///< Its path, dyld's own string.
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
    const int i = g_imageCount.load();
    if (i >= kMaxImages)
        return;
    g_images[static_cast<std::size_t>(i)].path = info.dli_fname;
    g_images[static_cast<std::size_t>(i)].base.store(reinterpret_cast<quintptr>(header));
    g_imageCount.store(i + 1);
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

/// @brief Writes the record of signal @p sig, which stopped the thread at @p context.
SONDE_NOT_INSTRUMENTED void writeRecord(int sig, const void *context)
{
    const int fd = ::open(g_path.data(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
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
        out.flush(); // what is known so far, in case unwinding faults
        RawStack stack;
        StackCapture::crashStack(context, stack);
        for (int i = 0; i < stack.count; ++i)
            out.text("\nframe ").hex(stack.pcs[static_cast<std::size_t>(i)]);
#  if defined(Q_OS_LINUX)
        // The process's mappings say which module each frame is in.
        out.text("\nmaps\n");
        out.flush();
        const int maps = ::open("/proc/self/maps", O_RDONLY | O_CLOEXEC);
        if (maps >= 0) {
            std::array<char, 4096> chunk{ };
            for (ssize_t n = 0; (n = ::read(maps, chunk.data(), chunk.size())) > 0;)
                out.raw(chunk.data(), static_cast<std::size_t>(n));
            ::close(maps);
        }
#  else
        const int images = g_imageCount.load();
        for (int i = 0; i < images; ++i) {
            const Image &image = g_images[static_cast<std::size_t>(i)];
            const quintptr base = image.base.load();
            if (base != 0 && image.path != nullptr)
                out.text("\nimage ").hex(base).text(" ").text(image.path);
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

/// @brief The index of @p sig in kSignals, or -1.
SONDE_NOT_INSTRUMENTED int indexOf(int sig)
{
    for (std::size_t i = 0; i < kSignals.size(); ++i) {
        if (kSignals[i] == sig)
            return static_cast<int>(i);
    }
    return -1;
}

/// @brief Sonde's handler: writes the record, then hands the signal on to the handler that
///        was there before, or to the default action, which ends the process.
// NOLINTNEXTLINE(misc-const-correctness): sa_sigaction's type
SONDE_NOT_INSTRUMENTED void onFatalSignal(int sig, siginfo_t *info, void *context)
{
    const int savedErrno = errno;
    if (!g_writing.exchange(true))
        writeRecord(sig, context);
    errno = savedErrno;
    const int i = indexOf(sig);
    if (i < 0)
        return;
    const struct sigaction &previous = g_previous[static_cast<std::size_t>(i)];
    sigaction(sig, &previous, nullptr);
    if (takesInfo(previous)) {
        if (previous.sa_sigaction != nullptr)
            previous.sa_sigaction(sig, info, context);
    } else if (previous.sa_handler != SIG_DFL && previous.sa_handler != SIG_IGN) {
        previous.sa_handler(sig);
    }
    // If it returned: the default action. The signal is blocked until this handler returns,
    // and then ends the process, as a faulting instruction run again would.
    struct sigaction fallback = { };
    fallback.sa_handler = SIG_DFL;
    sigemptyset(&fallback.sa_mask);
    sigaction(sig, &fallback, nullptr);
    (void)raise(sig);
}

/// @brief Installs the handlers, on the event loop's turn after install() asked.
void installNow()
{
    // Not if the server went before this turn.
    if (g_installed.load() || g_path[0] == '\0')
        return;
    StackCapture::prepareCrashStack();
#  if defined(Q_OS_MACOS)
    _dyld_register_func_for_add_image(addImage);
#  endif
    struct sigaction sa = { };
    sa.sa_sigaction = onFatalSignal;
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
    sigemptyset(&sa.sa_mask);
    for (std::size_t i = 0; i < kSignals.size(); ++i)
        sigaction(kSignals[i], &sa, &g_previous[i]);
    g_installed.store(true);
}

} // namespace

void install(const QString &socketPath)
{
    if (qEnvironmentVariable("SONDE_CRASH_RECORD") == QLatin1String("0"))
        return;
    const QByteArray path = QFile::encodeName(CrashReport::path(socketPath));
    // The first socket's, while it listens.
    if (path.isEmpty() || path.size() >= static_cast<qsizetype>(g_path.size())
        || g_path[0] != '\0') {
        return;
    }
    std::memcpy(g_path.data(), path.constData(), static_cast<std::size_t>(path.size()));
    g_path[static_cast<std::size_t>(path.size())] = '\0';
    // After the application's own start-up, which may install handlers of its own (KCrash):
    // Sonde's then runs first, and hands on to theirs.
    if (QCoreApplication *app = QCoreApplication::instance())
        QMetaObject::invokeMethod(app, [] { installNow(); }, Qt::QueuedConnection);
}

void uninstall()
{
    g_path[0] = '\0';
    if (!g_installed.exchange(false))
        return;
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

void uninstall() { }

#endif

void forget(const QString &socketPath)
{
    const QString path = CrashReport::path(socketPath);
    if (!path.isEmpty() && LocalName::ownedHere(path))
        QFile::remove(path);
}

} // namespace Sonde::Detail::CrashRecord
