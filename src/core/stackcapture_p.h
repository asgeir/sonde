#pragma once

/// @file stackcapture_p.h
/// @brief Private: taking a sample of another thread's call stack, and naming its frames
///        (design 0016).

#include <sonde/sonde_core_export.h>

#include <QtCore/QJsonArray>
#include <QtCore/QJsonObject>
#include <QtCore/QString>

#include <array>
#include <chrono>

namespace Sonde::Detail {

/// @brief A sample of a thread's stack: return addresses, innermost first.
struct RawStack
{
    /// @brief The most frames kept (design 0016: at most 64 per sample).
    static constexpr int kCapacity = 64;
    std::array<quintptr, kCapacity> pcs{ }; ///< Program counters; [0] is where the thread was.
    int count = 0; ///< How many of pcs are set.
    /// @brief Index of a frame taken from the link register (arm64 macOS) rather than
    ///        the stack, or -1. It is dropped if it turns out to be in the same function
    ///        as the frame before it (a stale value, not the caller).
    int linkRegisterIndex = -1;
};

/// @brief Taking samples of one thread's stack from another thread. One thread in the
///        process at a time can be the target.
///
/// The rules that keep it safe (design 0016): between suspending the target and resuming
/// it, or in the signal handler, the code allocates nothing, takes no lock and is not
/// instrumented by a sanitizer; it reads only the target's own stack, within its bounds.
class SONDE_CORE_EXPORT StackCapture
{
public:
    /// @brief Makes the calling thread the target. Call it on that thread. Returns why it
    ///        can't, or an empty string: another thread is already the target, or (Linux)
    ///        the application has handlers on the signals Sonde would use.
    static QString prepare();
    /// @brief Stops targeting the thread; call it once no capture() can be running.
    static void release();
    /// @brief Takes a sample of the target's stack into @p out, waiting at most @p timeout
    ///        (Linux: for the signal handler to run). Returns why there is no sample, or an
    ///        empty string. Never call it on the target thread.
    static QString capture(RawStack &out, std::chrono::milliseconds timeout);
    /// @brief The signal used on Linux, or 0.
    static int signalNumber();
    /// @brief Linux: why the signal isn't SIGURG, which a debugger passes through, when the
    ///        application handles SIGURG (design 0135); otherwise an empty string.
    static QString signalNote();

    /// @brief Another thread of the process, to sample once (design 0061).
    struct OtherThread
    {
        quint64 id = 0; ///< The system's id of the thread.
        QString name; ///< Its name, as the system has it (QThread sets it from objectName).
        quintptr handle = 0; ///< macOS: its port; Windows: an open handle. Freed by release().
    };
    /// @brief Every thread of the process but the calling one and the target, at most
    ///        @p limit; release() them when done. Allocates: call it while every thread runs.
    static QList<OtherThread> otherThreads(int limit);
    /// @brief Takes one sample of @p thread's stack into @p out, as capture() does the
    ///        target's. Never call it on that thread.
    static QString captureOther(const OtherThread &thread, RawStack &out,
                                std::chrono::milliseconds timeout);
    /// @brief Frees what otherThreads() opened.
    static void release(QList<OtherThread> &threads);
    /// @brief Why sampling has stopped for good (Linux: a sampled thread stopped inside the
    ///        signal handler, design 0090), or an empty string while it hasn't.
    static QString stopped();
    /// @brief Tests only: keeps the Linux signal handler waiting, once it has claimed a
    ///        request, until called again with false.
    static void holdHandlerForTest(bool hold);
    /// @brief Tests only: turns sampling on again after samplingStopped(), once the held
    ///        handler has finished.
    static void resumeSamplingForTest();

    /// @brief Readies crashStack() before any crash (design 0139): loads what it needs, so
    ///        that it allocates nothing later. Call it on any thread, once.
    static void prepareCrashStack();
    /// @brief The stack of the calling thread where a fatal signal stopped it, taken in the
    ///        signal's handler from the handler's @p context, into @p out: [0] is where it
    ///        stopped (design 0139). Empty on Windows. On Linux libgcc's unwinder does it,
    ///        which isn't async-signal-safe: it may fault on a broken stack, or wait for a
    ///        lock, so the caller has to be ready to give it up.
    static void crashStack(const void *context, RawStack &out);
#if defined(Q_OS_LINUX)
    /// @brief Where the fatal signal with the handler's @p context stopped the thread.
    ///        Async-signal-safe.
    static quintptr crashAddress(const void *context);
#endif
};

/// @brief Names frames, and collects the modules they are in, for the samples of one event.
///        Runs on the sampler thread, after the target runs again: it allocates and may
///        take the loader's locks.
class SONDE_CORE_EXPORT FrameNamer
{
public:
    /// @brief The frames of @p stack, as JSON objects: "module" (an index into modules()),
    ///        "offset", and "name", "file" and "line" when they are certain (design 0016).
    QJsonArray frames(const RawStack &stack);
    /// @brief The modules seen so far: "name", "path", "base" (hex) and "buildId".
    QJsonArray modules() const { return m_modules; }

private:
    /// @brief The index of the module that contains @p pc in m_modules, adding it if
    ///        needed; -1 if no module does. Sets @p base to its load address.
    int moduleIndex(quintptr pc, quintptr &base);

    QJsonArray m_modules; ///< As modules() returns.
    QList<quintptr> m_bases; ///< Load address of each entry of m_modules.
};

/// @brief The frames at the top of a sample that foldLibraryFrames() always keeps.
inline constexpr qsizetype kTopFramesKept = 5;

/// @brief @p frames with each run of two or more library frames below the top
///        kTopFramesKept folded into one entry, `{"folded": n, "modules": [names]}`; the
///        application's frames and the bottom frame are kept (design 0047).
/// @details A library frame is one in a Qt or system module, or a function in the C++
///          standard library's namespaces (templates instantiated in the application's own
///          binary, such as `std::_Bind`).
/// @param frames A sample's frames, top first, as FrameNamer::frames() gives them.
/// @param modules The modules their `module` fields index.
SONDE_CORE_EXPORT QJsonArray foldLibraryFrames(const QJsonArray &frames, const QJsonArray &modules);

/// @brief The samples of one stall as text, one frame per line: identical samples folded,
///        the top @p topFrames frames of each, and the rest summarised (design 0016); a
///        sample with "idle" as one line (design 0080).
SONDE_CORE_EXPORT QString formatSamples(const QJsonArray &samples, const QJsonArray &modules,
                                        int topFrames = 20);

/// @brief Whether a thread with these @p frames (named, top first, not yet folded) is idle:
///        "event loop" when Qt's event dispatcher waits at its top, "thread pool" when a
///        QThreadPool thread waits for work, "system" when it has only C frames (the
///        system's own); else an empty string (design 0061).
SONDE_CORE_EXPORT QString idleIn(const QJsonArray &frames);

/// @brief What one sample of a stalled thread shows (design 0080).
enum class SampleKind {
    Waiting, ///< Waiting in its event loop (or a thread pool): idleIn() says so.
    Busy, ///< In code that isn't a wait: a named C++ function.
    Unknown, ///< No telling: unnamed frames, or none of C++.
};

/// @brief What a sample with these @p frames (named, top first, not yet folded) shows.
SONDE_CORE_EXPORT SampleKind sampleKind(const QJsonArray &frames);

/// @brief The other threads of a stall as text (design 0061): each thread that isn't idle
///        with its top @p topFrames frames; the idle ones and those not sampled by name.
/// @param threads Each: "id", "name", and "frames" and "idle", or "notSampled".
SONDE_CORE_EXPORT QString formatThreads(const QJsonArray &threads, const QJsonArray &modules,
                                        int topFrames = 12);

} // namespace Sonde::Detail
