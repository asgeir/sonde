/// @file crashrecord.cpp
/// @brief Private: Sonde::Detail::CrashRecord, a fatal signal written down beside the local
///        socket (designs 0139 and 0155).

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
#  include <poll.h>
#  include <pthread.h>
#  include <sys/stat.h>
#  include <unistd.h>
#endif
#if defined(Q_OS_LINUX)
#  include <sys/syscall.h>
#  include <sys/uio.h>
#elif defined(Q_OS_MACOS)
#  include <dlfcn.h>
#  include <mach-o/dyld.h>
#  include <sys/ucontext.h>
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

/// @brief How many handlers Sonde keeps for one signal: those it replaced each time it installed
///        its own. Two in one life of a server (design 0155); more if servers come and go under
///        handlers that the application installs meanwhile. Each has a handler function of
///        Sonde's to itself, a level, so that whoever calls one says which it is.
constexpr int kMaxLevels = 4;
/// @brief The handlers Sonde's replaced, by the level of Sonde's and the index of the signal in
///        kSignals. Level 0 replaced what was there before Sonde's; level 1, what the
///        application installed over that, which may hand a signal back to level 0.
std::array<std::array<struct sigaction, kSignals.size()>, kMaxLevels> g_previous{ };
/// @brief Whether Sonde's handler has put the one it replaced back, for good, to call it.
std::array<std::array<std::atomic<bool>, kSignals.size()>, kMaxLevels> g_steppedAside{ };
/// @brief How often handlers were installed: what a thread left behind before the last time, as
///        its handler jumped out of a fault it repaired, no longer counts.
std::atomic<int> g_generation{ 0 };
/// @brief Two buffers for the record's path, NUL-terminated: one the handler reads, one to
///        write the next path in.
std::array<std::array<char, 1024>, 2> g_paths{ };
/// @brief The one of g_paths in use; nullptr while nothing is recorded.
std::atomic<const char *> g_path{ nullptr };
/// @brief The thread writing the record, as pthread_self(); 0 if none has.
std::atomic<quintptr> g_writer{ 0 };
/// @brief The signal it was for, and g_generation then.
std::atomic<int> g_writerSignal{ 0 };
std::atomic<int> g_writerGeneration{ 0 };
/// @brief What a handler that Sonde called put in its own place, without being Sonde's: the
///        next to call, for the same signal in the same thread. Two threads may crash at once.
struct HandedTo
{
    std::atomic<quintptr> thread{ 0 }; ///< Whose it is, as pthread_self(); 0 if free.
    int signal = 0; ///< The signal.
    int generation = 0; ///< g_generation then.
    struct sigaction action = { }; ///< What to call.
};
/// @brief If more threads than these crash at once, what the others' handlers put in place is
///        left there, without Sonde's over it.
std::array<HandedTo, 16> g_handedTo{ };
/// @brief The path of the record that g_writer has written; nullptr until it has.
std::atomic<const char *> g_written{ nullptr };
/// @brief The sockets listened on, the recorded one first, and whether the handlers are
///        installed: guarded by installMutex(), and not read by the handler.
struct Installation
{
    QStringList sockets; ///< Each as install() was given it.
    bool installed = false; ///< Whether the handlers are installed.
    /// How many levels are in use for each signal.
    std::array<int, kSignals.size()> kept{ };
};
/// @brief What standard error was when the handlers were installed: a file's device and inode,
///        and whether it was open.
struct LogFile
{
    dev_t device = 0; ///< Its device.
    ino_t inode = 0; ///< Its inode.
    bool open = false; ///< Whether there was one.
};
/// @brief The one that the handler reads, and one to write the next in.
std::array<LogFile, 2> g_logs{ };
/// @brief The one of g_logs in use; nullptr before the first.
std::atomic<const LogFile *> g_log{ nullptr };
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

#  if defined(Q_OS_MACOS)
/// @brief The crashed thread's stack: static, as the handler may run on a small stack.
RawStack g_stack;
#  else
/// @brief What is copied of /proc/self/maps at a time: static, for the same reason.
std::array<char, 4096> g_chunk{ };
#  endif

#  if defined(SONDE_EH_UNWIND)
/// @brief The most of the stack the record has, from the stack pointer up (design 0147).
constexpr quintptr kStackBytes = quintptr{ 1 } * 1024 * 1024;
/// @brief How much of the stack is read at a time, up to a boundary of this size: no page is
///        smaller, so a read is of one page.
constexpr quintptr kPieceBytes = 4096;

/// @brief A range of addresses.
struct Range
{
    quintptr low = 0; ///< The first.
    quintptr high = 0; ///< One past the last.
};

/// @brief The registers of the crashed thread. This and what follows are static, for the
///        same reason as g_chunk.
EhUnwind::Registers g_registers{ };
/// @brief The piece of the stack last read.
std::array<quintptr, kPieceBytes / sizeof(quintptr)> g_piece{ };
/// @brief The executable mappings, by address.
std::array<Range, 4096> g_code{ };

/// @brief Notes the mappings a crash's record needs, from the text of /proc/self/maps as it
///        is read, in any pieces: the executable ones, in g_code, and the stack's.
class MapsScanner
{
public:
    /// @brief Looks for the stack that the stack pointer @p sp is in.
    SONDE_NOT_INSTRUMENTED explicit MapsScanner(quintptr sp) : m_sp(sp) { }

    /// @brief Reads @p size more characters at @p text.
    SONDE_NOT_INSTRUMENTED void feed(const char *text, std::size_t size)
    {
        for (std::size_t i = 0; i < size; ++i)
            feed(text[i]);
    }
    /// @brief Whether the record keeps @p word: it points to code, or into the stack from the
    ///        stack pointer up. Anything else may be the application's data (design 0147).
    SONDE_NOT_INSTRUMENTED bool keeps(quintptr word) const
    {
        if (word >= m_sp && word < m_stack.high)
            return true;
        std::size_t low = 0;
        std::size_t high = m_codes;
        while (low < high) {
            const std::size_t middle = low + (high - low) / 2;
            if (g_code[middle].high <= word) {
                low = middle + 1;
            } else {
                high = middle;
            }
        }
        return low < m_codes && word >= g_code[low].low;
    }
    /// @brief The stack from the stack pointer up, or from its first page that can be read,
    ///        where an overflow left the stack pointer below it; empty if it is nowhere near.
    SONDE_NOT_INSTRUMENTED Range stack() const { return m_stack; }

private:
    /// @brief What of a line is read: `start-end perms ...`.
    enum Field : quint8 { Start, End, Permissions, Rest };

    /// @brief Reads one more character.
    SONDE_NOT_INSTRUMENTED void feed(char c)
    {
        if (c == '\n') {
            m_field = Start;
            m_line = { };
            m_readable = false;
            m_executable = false;
        } else if (m_field == Start || m_field == End) {
            quintptr &value = m_field == Start ? m_line.low : m_line.high;
            if (c >= '0' && c <= '9') {
                value = value * 16 + static_cast<quintptr>(c - '0');
            } else if (c >= 'a' && c <= 'f') {
                value = value * 16 + static_cast<quintptr>(c - 'a' + 10);
            } else {
                m_field = m_field == Start ? End : Permissions;
            }
        } else if (m_field == Permissions) {
            m_readable = m_readable || c == 'r';
            m_executable = m_executable || c == 'x';
            if (c == ' ') {
                m_field = Rest;
                note();
            }
        }
    }
    /// @brief Notes the mapping of the line read. They come in the order of their addresses.
    SONDE_NOT_INSTRUMENTED void note()
    {
        if (m_executable) {
            if (m_codes > 0
                && (g_code[m_codes - 1].high == m_line.low || m_codes == g_code.size())) {
                g_code[m_codes - 1].high = m_line.high; // adjacent, or no room: together
            } else {
                g_code[m_codes++] = m_line;
            }
        }
        if (m_readable && m_stack.high == 0 && m_line.high > m_sp
            && (m_line.low <= m_sp || m_line.low - m_sp <= kStackBytes)) {
            m_stack = { m_line.low > m_sp ? m_line.low : m_sp, m_line.high };
        }
    }

    quintptr m_sp; ///< The crashed thread's stack pointer.
    Range m_stack; ///< As stack() returns.
    std::size_t m_codes = 0; ///< How much of g_code is used.
    Field m_field = Start; ///< What is being read.
    Range m_line; ///< The mapping being read.
    bool m_readable = false; ///< Whether it can be read.
    bool m_executable = false; ///< Whether it holds code.
};

/// @brief Writes the registers and the stack that unwinding needs, for the program that reads
///        the record to unwind (design 0147): only the words that @p maps keeps.
SONDE_NOT_INSTRUMENTED void writeStack(Writer &out, const MapsScanner &maps)
{
    for (std::size_t i = 0; i < g_registers.values.size(); ++i) {
        const quintptr value = EhUnwind::stripSignature(g_registers.values[i]);
        if (maps.keeps(value))
            out.text("reg ").number(static_cast<qint64>(i)).text(" ").hex(value).text("\n");
    }
    const Range stack = maps.stack();
    constexpr quintptr kWord = sizeof(quintptr);
    quintptr at = (stack.low + kWord - 1) / kWord * kWord;
    const quintptr end =
            stack.high - stack.low > kStackBytes ? stack.low + kStackBytes : stack.high;
    while (at < end) {
        const quintptr boundary = (at / kPieceBytes + 1) * kPieceBytes;
        const quintptr size = ((boundary < end ? boundary : end) - at) / kWord * kWord;
        if (size == 0)
            return;
        iovec local = { g_piece.data(), size };
        iovec remote = { reinterpret_cast<void *>(at), size };
        // A system call: it fails where the memory can't be read, and can't fault.
        const long copied = syscall(SYS_process_vm_readv, getpid(), &local, 1UL, &remote, 1UL, 0UL);
        if (copied <= 0)
            return;
        const std::size_t words = static_cast<std::size_t>(copied) / kWord;
        for (std::size_t i = 0; i < words; ++i) {
            const quintptr value = EhUnwind::stripSignature(g_piece[i]);
            if (maps.keeps(value))
                out.text("stack ").hex(at + i * kWord).text(" ").hex(value).text("\n");
        }
        at += size;
    }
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
        // Where it crashed, the process's mappings, which say which module each frame is in,
        // and what the stack is unwound from, by the program that reads this (design 0147).
        out.text("\nat ")
                .hex(context == nullptr ? 0 : StackCapture::crashAddress(context))
                .text("\nmaps\n");
        out.flush();
#    if defined(SONDE_EH_UNWIND)
        g_registers = { };
        if (context != nullptr)
            StackCapture::crashRegisters(context, g_registers);
        MapsScanner scanner(g_registers.values[EhUnwind::kStackPointer]);
#    endif
        const int maps = ::open("/proc/self/maps", O_RDONLY | O_CLOEXEC);
        if (maps >= 0) {
            for (ssize_t n = 0; (n = ::read(maps, g_chunk.data(), g_chunk.size())) > 0;) {
                out.raw(g_chunk.data(), static_cast<std::size_t>(n));
#    if defined(SONDE_EH_UNWIND)
                scanner.feed(g_chunk.data(), static_cast<std::size_t>(n));
#    endif
            }
            ::close(maps);
        }
#    if defined(SONDE_EH_UNWIND)
        writeStack(out, scanner);
#    endif
        out.text("end 1\n");
#  else
        g_stack.count = 0;
        if (context != nullptr)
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

/// @brief Makes this thread, @p self, the writer if the record there is of a fault from before the
///        handlers were last installed: the application has gone on since, if by jumping out of
///        the handler that repaired it.
SONDE_NOT_INSTRUMENTED bool takeOver(quintptr self)
{
    const char *written = g_written.load();
    if (written == nullptr || g_writerGeneration.load() == g_generation.load()
        || !g_written.compare_exchange_strong(written, nullptr)) {
        return false;
    }
    g_writer.store(self);
    return true;
}

/// @brief Records signal @p sig, once: a thread that crashes while another writes waits for
///        it, up to three seconds, or ending the process would cut the record short.
///        Not inlined, as sayInLog() isn't: their buffers would stay on the stack, perhaps a
///        small signal stack, while the application's handlers run.
/// @return The record's path if this call wrote it, else nullptr.
SONDE_NOT_INSTRUMENTED Q_NEVER_INLINE const char *recordOnce(int sig, const void *context)
{
    const char *path = g_path.load();
    if (path == nullptr)
        return nullptr;
    const auto self = thisThread();
    // Up to three seconds: far longer than writing takes.
    for (int i = 0; i < 300; ++i) {
        quintptr writer = 0;
        if (g_writer.compare_exchange_strong(writer, self) || takeOver(self)) {
            g_writerSignal.store(sig);
            g_writerGeneration.store(g_generation.load());
            writeRecord(path, sig, context);
            g_written.store(path);
            return path;
        }
        if (writer == self || g_written.load() != nullptr)
            break; // this thread crashed again in the handler, or the record is there
        // If the other's fault is repaired, its record goes, and this one is written.
        const timespec wait{ 0, 10'000'000 };
        nanosleep(&wait, nullptr);
    }
    return nullptr;
}

/// @brief The name of signal @p sig, one of kSignals.
SONDE_NOT_INSTRUMENTED const char *nameOf(int sig)
{
    switch (sig) {
    case SIGSEGV:
        return "SIGSEGV";
    case SIGBUS:
        return "SIGBUS";
    case SIGILL:
        return "SIGILL";
    case SIGFPE:
        return "SIGFPE";
    default:
        return "SIGABRT";
    }
}

/// @brief Whether a line can be written to standard error: it is still the file it was, not
///        one of the application's that was given its number, and takes a line without waiting.
SONDE_NOT_INSTRUMENTED bool logTakesALine()
{
    const LogFile *log = g_log.load();
    struct stat facts = { };
    if (log == nullptr || !log->open || ::fstat(STDERR_FILENO, &facts) != 0
        || facts.st_dev != log->device || facts.st_ino != log->inode) {
        return false;
    }
    // A pipe that is full would hold the crash up; one that nobody reads would end the
    // application by SIGPIPE.
    pollfd error = { STDERR_FILENO, POLLOUT, 0 };
    return ::poll(&error, 1, 0) == 1 && error.revents == POLLOUT;
}

/// @brief Says in the application's log that signal @p sig came, and that the stack is in the
///        record at @p path (design 0153); @p handled if a handler of the application's own is
///        called next, which may repair the fault.
SONDE_NOT_INSTRUMENTED Q_NEVER_INLINE void sayInLog(int sig, const char *path, bool handled)
{
    // A pipe that has room for anything has room for this much, and Writer's buffer too.
    constexpr std::size_t kLine = 512;
    constexpr std::size_t kWords = 160; // more than the words around the path
    if (!logTakesALine())
        return;
    Writer out(STDERR_FILENO);
    out.text(handled ? "Sonde: the application got a " : "Sonde: the application crashed: ")
            .text(nameOf(sig))
            .text(handled ? ", which its own handler takes next." : ".");
    if (2 * std::strlen(path) + kWords <= kLine)
        out.text(" The stack is in ").text(path).text(": sonde symbolize ").text(path);
    out.text("\n");
}

/// @brief The level of Sonde's whose handler @p action calls, or -1. With or without
///        SA_SIGINFO: signal() puts back a handler it returned earlier without it.
SONDE_NOT_INSTRUMENTED int levelOf(const struct sigaction &action);

/// @brief Installs Sonde's handler of @p level for @p sig.
SONDE_NOT_INSTRUMENTED void installOne(int sig, int level);

/// @brief Keeps @p action to be called next for @p sig in this thread.
/// @return Whether there was room.
SONDE_NOT_INSTRUMENTED bool handTo(int sig, const struct sigaction &action)
{
    const auto self = thisThread();
    for (HandedTo &one : g_handedTo) {
        quintptr none = 0;
        if (one.thread.compare_exchange_strong(none, self)) {
            one.signal = sig;
            one.generation = g_generation.load();
            one.action = action;
            return true;
        }
    }
    return false;
}

/// @brief Takes what handTo() kept for @p sig in this thread, into @p action.
/// @return Whether there was any.
SONDE_NOT_INSTRUMENTED bool takeHandedTo(int sig, struct sigaction &action)
{
    const auto self = thisThread();
    for (HandedTo &one : g_handedTo) {
        if (one.thread.load() != self || one.signal != sig)
            continue;
        const bool current = one.generation == g_generation.load();
        if (current)
            action = one.action;
        one.thread.store(0);
        if (current)
            return true;
    }
    return false;
}

/// @brief This thread goes on after the signal @p sig: the record it wrote of that, if it did,
///        goes.
SONDE_NOT_INSTRUMENTED void goOn(int sig)
{
    if (g_writer.load() != thisThread() || g_writerSignal.load() != sig)
        return;
    const char *path = g_written.load();
    if (path == nullptr || !g_written.compare_exchange_strong(path, nullptr))
        return; // another thread has taken over
    ::unlink(path);
    g_writer.store(0);
}

/// @brief A handler that Sonde's of @p level called for @p sig dealt with it: the application
///        goes on. @p entry is the action there was when Sonde's was called. @p recorded, if
///        that call wrote the record.
SONDE_NOT_INSTRUMENTED void repaired(int sig, int level, const struct sigaction &entry,
                                     bool recorded)
{
    // It has taken Sonde's place, for good; but if the application's handler called Sonde's
    // itself, that is still the one installed.
    const bool direct = levelOf(entry) != level;
    if (direct)
        sigaction(sig, &entry, nullptr);
    // That one may yet end the process: a Sonde's over it, which wrote the record, sees.
    if (!direct || recorded)
        goOn(sig);
}

/// @brief Sees what the handler of @p called did with @p sig: it is still in place if it
///        repaired the fault. @p level, @p entry and @p recorded are as repaired() has them; @p called is
///        @p entry if that one called Sonde's. @p generation is g_generation before the call.
SONDE_NOT_INSTRUMENTED void afterHandler(int sig, int level, const struct sigaction &called,
                                         const struct sigaction &entry, bool recorded,
                                         int generation)
{
    struct sigaction now = { };
    if (sigaction(sig, nullptr, &now) != 0 || !callsHandler(now))
        return;
    if (const int below = levelOf(now); below >= 0) {
        if (!takesInfo(now))
            installOne(sig, below); // it was put back by signal()
        // Registered both under and over Sonde's, it has only Sonde's to put back: for ever.
        const struct sigaction defaults = { };
        if (below >= level && generation == g_generation.load() && !handTo(sig, defaults))
            restoreDefault(sig);
        return;
    }
    if (now.sa_handler == called.sa_handler) {
        // abort() ends the process even if its handler returns.
        if (sig != SIGABRT)
            repaired(sig, level, entry, recorded);
        return;
    }
    // It put back one from before it, which is next, and may repair the fault: Sonde's stays
    // over that, to see.
    if (handTo(sig, now))
        installOne(sig, level);
}

/// @brief Whether the thread faulted, so that returning runs the instruction again; else the
///        signal was sent: kill(), raise() or abort(). @p context is the handler's.
SONDE_NOT_INSTRUMENTED bool isFault(int sig, const siginfo_t *info,
                                    [[maybe_unused]] const void *context)
{
#  if defined(Q_OS_MACOS) && defined(Q_PROCESSOR_ARM_64)
    // macOS gives a sent signal the code of a fault, with no sender. What stopped the thread
    // is then a system call (exception class 0x15), which is no fault. Not always: the
    // exception state is what last took the thread into the kernel by itself, so a thread
    // that a page fault stopped, and that ran on until the signal came, seems to have faulted.
    constexpr unsigned kClassShift = 26;
    constexpr unsigned kSystemCall = 0x15;
    if (context != nullptr
        && (static_cast<const ucontext_t *>(context)->uc_mcontext->__es.__esr >> kClassShift)
                == kSystemCall) {
        return false;
    }
#  endif
    // Linux gives sent signals a code of 0 or less; macOS, 0 or SI_USER and up for some.
    return sig != SIGABRT && info != nullptr && info->si_code > 0 && info->si_code < 0x10000;
}

/// @brief Calls the handler of @p previous for @p sig as the kernel would: once only, or with
///        the signals it asked for blocked.
// NOLINTNEXTLINE(misc-const-correctness): sa_sigaction's type
SONDE_NOT_INSTRUMENTED void callHandler(const struct sigaction &previous, int sig, siginfo_t *info,
                                        void *context)
{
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
    errno = afterErrno;
}

/// @brief Sonde's handler: writes the record, then lets happen what would have without it.
///
/// The handler that Sonde's of @p level replaced is next. If it hands the signal on, to Sonde's
/// of a lower level, that one's is, and so each is called once, the last installed first
/// (design 0155, D2). It is put back before it is called, for good: an application
/// that handles its own faults (a language runtime does) pays for one record, not one each. It
/// is called with the same arguments. If it returns with itself still in place, it has dealt
/// with the fault, and the application goes on: the record is removed. If it put another in
/// its place, it handed the signal on: Sonde's is called again, by the instruction run again
/// or the signal sent again. Where the default action was, the process ends, with the fault's
/// own siginfo.
// NOLINTNEXTLINE(misc-const-correctness): sa_sigaction's type
SONDE_NOT_INSTRUMENTED void onFatalSignal(int level, int sig, siginfo_t *info, void *context)
{
    const int savedErrno = errno;
    const int index = indexOf(sig);
    if (index < 0)
        return;
    const auto i = static_cast<std::size_t>(index);
    struct sigaction entry = { };
    sigaction(sig, nullptr, &entry);
    const int entryLevel = levelOf(entry);
    if (entryLevel == level && !takesInfo(entry)) {
        // The application put Sonde's back with signal(), so the system says nothing of the
        // signal. It is sent again as this returns, where the thread was stopped.
        installOne(sig, level);
        (void)raise(sig);
        errno = savedErrno;
        return;
    }
    // Called by the application's handler with the signal alone, there is nothing in the rest;
    // Sonde can't tell where the default action is in place meanwhile.
    const bool told = takesInfo(entry);
    const siginfo_t *const knownInfo = told ? info : nullptr;
    const void *const knownContext = told ? context : nullptr;
    const char *record = recordOnce(sig, knownContext);
    struct sigaction previous = { };
    if (!takeHandedTo(sig, previous))
        previous = g_previous[static_cast<std::size_t>(level)][i];
    // The application's handler called Sonde's itself, and stays the one installed, also if the
    // next one jumps out.
    const bool direct = entryLevel != level && callsHandler(entry);
    // Registered both under and over Sonde's, it would call Sonde's again, for ever.
    const quintptr writer = g_writer.load();
    if (direct && entry.sa_handler == previous.sa_handler
        && (writer == thisThread() || writer == 0)) {
        previous = { };
    }
    if (previous.sa_handler == SIG_DFL) {
        restoreDefault(sig);
    } else if (!direct || !callsHandler(previous)) {
        g_steppedAside[static_cast<std::size_t>(level)][i].store(true);
        sigaction(sig, &previous, nullptr);
    }
    const bool ignored = previous.sa_handler == SIG_IGN && told
            && !isFault(sig, knownInfo, knownContext) && sig != SIGABRT;
    if (record != nullptr && !ignored)
        sayInLog(sig, record, callsHandler(previous));
    errno = savedErrno;
    if (callsHandler(previous)) {
        const int generation = g_generation.load();
        callHandler(previous, sig, info, context);
        const int afterErrno = errno;
        afterHandler(sig, level, direct ? entry : previous, entry, record != nullptr, generation);
        errno = afterErrno;
        return;
    }
    if (ignored) {
        repaired(sig, level, entry, record != nullptr);
        errno = savedErrno;
        return;
    }
    // The default action: a fault happens again when this returns; a signal that was sent
    // has to be sent again. It is blocked until this returns. macOS can't tell the two apart
    // for certain (isFault()), so there it is sent again either way: after a fault, it ends
    // the process as this returns, before the instruction runs again.
#  if defined(Q_OS_MACOS)
    (void)raise(sig);
#  else
    if (!isFault(sig, knownInfo, knownContext))
        (void)raise(sig);
#  endif
}

/// @brief Sonde's handler of @p Level: a function of its own for each, so that the application's
///        handler, which has only the function it replaced, hands a signal on to the right one.
template <int Level>
// NOLINTNEXTLINE(misc-const-correctness): sa_sigaction's type
SONDE_NOT_INSTRUMENTED void handlerOf(int sig, siginfo_t *info, void *context)
{
    onFatalSignal(Level, sig, info, context);
}

/// @brief A handler as sigaction() takes one with SA_SIGINFO.
using Handler = void (*)(int, siginfo_t *, void *);
/// @brief Sonde's handlers, by level.
constexpr std::array<Handler, kMaxLevels> kHandlers = { handlerOf<0>, handlerOf<1>, handlerOf<2>,
                                                        handlerOf<3> };

int levelOf(const struct sigaction &action)
{
    for (std::size_t level = 0; level < kHandlers.size(); ++level) {
        struct sigaction ours = { };
        ours.sa_sigaction = kHandlers[level];
        if (action.sa_handler == ours.sa_handler)
            return static_cast<int>(level);
    }
    return -1;
}

void installOne(int sig, int level)
{
    struct sigaction sa = { };
    sa.sa_sigaction = kHandlers[static_cast<std::size_t>(level)];
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
    sigemptyset(&sa.sa_mask);
    sigaction(sig, &sa, nullptr);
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

/// @brief Notes what standard error is now, for the line in the log. With installMutex().
void noteLog()
{
    LogFile &log = g_log.load() == g_logs.data() ? g_logs[1] : g_logs[0];
    struct stat facts = { };
    log = { };
    if (::fstat(STDERR_FILENO, &facts) == 0)
        log = { facts.st_dev, facts.st_ino, true };
    g_log.store(&log);
}

/// @brief Installs Sonde's handler for the signal of index @p i over @p before, the action
///        there is, and keeps that. With installMutex().
void installOver(const struct sigaction &before, std::size_t i)
{
    int &kept = g_installation.kept[i];
    int level = 0;
    // One that Sonde's stepped aside for, and that has repaired a fault, keeps its level.
    for (; level < kept; ++level) {
        const auto at = static_cast<std::size_t>(level);
        if (g_steppedAside[at][i].load() && g_previous[at][i].sa_handler == before.sa_handler) {
            break;
        }
    }
    if (level == kMaxLevels)
        return;
    // One registered again over Sonde's has only Sonde's left to hand on to: what was before it
    // is lost, and calling it once more would lead back here.
    for (int below = 0; below < level; ++below) {
        struct sigaction &other = g_previous[static_cast<std::size_t>(below)][i];
        if (callsHandler(before) && other.sa_handler == before.sa_handler)
            other = { };
    }
    // Kept first: a signal may come as soon as the handler is installed.
    g_previous[static_cast<std::size_t>(level)][i] = before;
    g_steppedAside[static_cast<std::size_t>(level)][i].store(false);
    kept = level + 1;
    installOne(kSignals[i], level);
}

/// @brief Installs the handlers where Sonde's isn't the one there is. With installMutex().
void installHandlers()
{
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
    noteLog();
    g_generation.fetch_add(1);
    for (std::size_t i = 0; i < kSignals.size(); ++i) {
        struct sigaction before = { };
        sigaction(kSignals[i], nullptr, &before);
        if (const int level = levelOf(before); level >= 0) {
            // Any over it have been removed by the application.
            g_installation.kept[i] = level + 1;
            if (!takesInfo(before))
                installOne(kSignals[i], level); // it was put back by signal()
            continue;
        }
#  if defined(Q_OS_MACOS)
        // macOS doesn't say whether a handler was installed for one signal only
        // (SA_RESETHAND). Put back without that, one that only logs would run for ever, on the
        // same fault: the application keeps the signals it handles.
        if (callsHandler(before))
            continue;
#  endif
        installOver(before, i);
    }
    g_installation.installed = true;
}

/// @brief Whether this thread is in a handler of a fatal signal: that one is blocked then, and
///        no longer after a handler has jumped out with siglongjmp().
bool inHandler()
{
    sigset_t blocked = { };
    pthread_sigmask(SIG_BLOCK, nullptr, &blocked);
    return sigismember(&blocked, g_writerSignal.load()) == 1;
}

/// @brief On the event loop's turn after install(): puts Sonde's handlers over those that the
///        application installed as it started (design 0155, D1).
void installAgain()
{
    const QMutexLocker lock(&installMutex());
    // Not if the server went before this turn.
    if (!g_installation.installed || g_path.load() == nullptr)
        return;
    if (g_writer.load() == thisThread()) {
        if (inHandler())
            return; // the application crashed, and its handler runs an event loop
        goOn(g_writerSignal.load()); // it had a fault as it started, and survived that
    }
    installHandlers();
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
    // At once, for a crash while the application starts; the application's thread waits for
    // the server to listen, so it installs none of its own meanwhile. And again after its
    // start-up, which may install handlers (KCrash): Sonde's then runs first, and hands on.
    installHandlers();
    if (QCoreApplication *app = QCoreApplication::instance())
        QMetaObject::invokeMethod(app, [] { installAgain(); }, Qt::QueuedConnection);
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
        // Only where Sonde's is still the one: what the application installed since stays, and
        // may hand a signal on to Sonde's, which then only hands it on.
        if (sigaction(kSignals[i], nullptr, &current) != 0)
            continue;
        if (const int level = levelOf(current); level >= 0) {
            g_installation.kept[i] = level;
            sigaction(kSignals[i], &g_previous[static_cast<std::size_t>(level)][i], nullptr);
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
