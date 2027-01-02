#pragma once

/// @file stackcapture_p.h
/// @brief Private: taking a sample of another thread's call stack, and naming its frames
///        (design 0016).

#include "ehframe_p.h"

#include <sonde/sonde_core_export.h>

#include <QtCore/QJsonArray>
#include <QtCore/QJsonObject>
#include <QtCore/QString>

#include <array>
#include <chrono>
#include <functional>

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
    /// @brief The calling thread's own stack into @p out, from the caller at the return address
    ///        @p below on: the frames above it, Sonde's, are left out (design 0150). Needs no
    ///        prepare(), sends no signal and stops no thread, so any thread may call it; not in
    ///        a signal handler. Returns whether it has any frames.
    static bool here(const void *below, RawStack &out);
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
    /// @brief Tests only: on Linux, signal a thread even if it blocks the signal, as before
    ///        design 0173, so a request can be made to time out.
    static void skipMaskCheckForTest(bool skip);

#if defined(Q_OS_MACOS)
    /// @brief The stack of the calling thread where a fatal signal stopped it, taken in the
    ///        signal's handler from the handler's @p context, into @p out: [0] is where it
    ///        stopped (design 0139). Async-signal-safe.
    static void crashStack(const void *context, RawStack &out);
#elif defined(Q_OS_LINUX)
    /// @brief Where the fatal signal with the handler's @p context stopped the thread.
    ///        Async-signal-safe.
    static quintptr crashAddress(const void *context);
#  if defined(SONDE_EH_UNWIND)
    /// @brief The registers of the thread that the signal with the handler's @p context
    ///        stopped, into @p out (design 0147). Async-signal-safe.
    static void crashRegisters(const void *context, EhUnwind::Registers &out);
#  endif
#endif
};

/// @brief The memory a loaded module takes: [low, high); both 0 if unknown.
struct ModuleRange
{
    quintptr low = 0; ///< Its first address: what a frame's offset counts from.
    quintptr high = 0; ///< One past its last.
    /// @brief Whether @p address is in it.
    bool contains(quintptr address) const { return address >= low && address < high; }
};

/// @brief Where the module that contains @p address is.
SONDE_CORE_EXPORT ModuleRange moduleRange(quintptr address);

/// @brief A number that changes when the module at @p address may have been unloaded, and
///        perhaps another loaded there. Cheap: it is asked for with each event.
quint64 loadedModulesMark(quintptr address);

/// @brief The name of the function that contains @p pc, a return address, if it is one of the
///        few of Qt's that an event's stack is read by (designs 0150, 0151): Windows only, where
///        Qt's frames have no name without its PDBs. Elsewhere an empty string.
SONDE_CORE_EXPORT QString landmarkName(quintptr pc);

/// @brief The index of the frame of @p frames (named, top first, not folded) nearest the top
///        that is the application's own code, or -1 (design 0150). It looks no further down
///        than the innermost event loop: what is below that didn't cause what happens now.
/// @param signal The name of the signal whose emission the stack is of, if any: the signal's
///        own function, in the application's module, isn't what emitted it.
/// @param classes The classes of the object that the event is about, if it may be going: their
///        destructors aren't what deleted it (design 0151).
SONDE_CORE_EXPORT int causeIn(const QJsonArray &frames, const QJsonArray &modules,
                              const QString &signal = { }, const QStringList &classes = { });

/// @brief What decidedIn() found.
struct Decision
{
    int frame = -1; ///< Index of the function of Qt's that decided to, or -1.
    bool certain = false; ///< It did decide; else it only says how.
    int end = 0; ///< Index of the first frame not looked at: an event loop's or Sonde's.
    bool destroying = false; ///< The widget or window was hidden or deleted by its destructor.
};

/// @brief The function of Qt's in @p frames (named, top first, not folded) that decided to show,
///        hide or delete something, such as QMenu::keyPressEvent() for Escape (design 0151): the
///        nearest one that doesn't only carry it out or deliver an event. If there is none, the
///        outermost of those that at least say how, such as QDialog::done(). It looks no
///        further down than causeIn() does.
SONDE_CORE_EXPORT Decision decidedIn(const QJsonArray &frames, const QJsonArray &modules);

/// @brief @p name, a function's demangled name, without its parameters: "QMenu::keyPressEvent()".
SONDE_CORE_EXPORT QString plainFunctionName(const QString &name);

/// @brief @p name, a function's demangled name, with its parameters elided:
///        "Ns::Class::method(…) const".
SONDE_CORE_EXPORT QString shortFunctionName(const QString &name);

/// @brief @p frames as text, one line each, after @p indent; the first folded run's line,
///        not one "as before", ends with @p afterFirstFolded (design 0196).
SONDE_CORE_EXPORT QString formatFrames(const QJsonArray &frames, const QJsonArray &modules,
                                       const QString &indent,
                                       const QString &afterFirstFolded = { });

/// @brief Reads the symbols that naming an event's stack may need, those of the application's
///        own modules (Linux, Windows): on another thread, so that the application's
///        first event doesn't wait for it. @p stop is asked before each module: true ends it.
void readApplicationsTables(const std::function<bool()> &stop);

/// @brief Names frames, and collects the modules they are in, for the samples of one event.
///        Runs on the sampler thread, after the target runs again: it allocates and may
///        take the loader's locks.
class SONDE_CORE_EXPORT FrameNamer
{
public:
    /// @brief Which modules' own symbols, an ELF file's table or a PDB, may be read for a name.
    enum class Tables : quint8 {
        All, ///< Every module's.
        /// @brief Not Qt's and the system's: a self-built Qt has several, and reading them
        ///        would hold up the thread that asks by tens of milliseconds or more.
        Applications,
    };
    FrameNamer() = default;
    /// @brief Reads only the symbol tables that @p tables says.
    explicit FrameNamer(Tables tables) : m_tables(tables) { }

    /// @brief The frames of @p stack, as JSON objects: "module" (an index into modules()),
    ///        "offset", and "name", "file" and "line" when they are certain (design 0016).
    QJsonArray frames(const RawStack &stack);
    /// @brief The modules seen so far: "name", "path", "base" (hex) and "buildId", and "own" for
    ///        a library in a system folder that isn't stripped, so was built here.
    QJsonArray modules() const { return m_modules; }

private:
    /// @brief The index of the module that contains @p pc in m_modules, adding it if
    ///        needed; -1 if no module does. Sets @p base to its load address.
    int moduleIndex(quintptr pc, quintptr &base);

    QJsonArray m_modules; ///< As modules() returns.
    QList<quintptr> m_bases; ///< Load address of each entry of m_modules.
    QList<bool> m_readable; ///< Whether m_tables allows each entry's table.
    Tables m_tables = Tables::All; ///< As the constructor takes it.
};

/// @brief The frames at the top of a stack that foldLibraryFrames() keeps with TopFrames::Five.
inline constexpr qsizetype kTopFramesKept = 5;
/// @brief The application's function is near, for TopFrames::WhereAndCalled, if it is one of
///        this many frames at the top.
inline constexpr qsizetype kNearFrames = 16;

/// @brief Which library frames at the top of a stack foldLibraryFrames() keeps.
enum class TopFrames : quint8 {
    Five, ///< The first kTopFramesKept, whatever they are (design 0047).
    /// @brief The top one, where the thread was, and the one that the application's function
    ///        called; if that function isn't near, the first kTopFramesKept and that one
    ///        (design 0152).
    WhereAndCalled,
};

/// @brief @p frames with each run of two or more library frames, but for those at the top that
///        @p top keeps, folded into one entry, `{"folded": n, "modules": [names]}`; the
///        application's frames and the bottom frame are kept (design 0047).
/// @details A library frame is one in a Qt or system module, or a function in the C++
///          standard library's namespaces (templates instantiated in the application's own
///          binary, such as `std::_Bind`).
///          A run already folded counts with the library frames around it, so frames that
///          got their names later can be folded again (design 0149).
/// @param frames A sample's frames, top first, as FrameNamer::frames() gives them.
/// @param modules The modules their `module` fields index.
SONDE_CORE_EXPORT QJsonArray foldLibraryFrames(const QJsonArray &frames, const QJsonArray &modules,
                                               TopFrames top = TopFrames::Five);

/// @brief @p frames, a stall's, folded as foldLibraryFrames() does with
///        TopFrames::WhereAndCalled, and with the run they share with
///        @p before, the sample taken before them, as one entry,
///        `{"folded": n, "asBefore": true}` (design 0149).
/// @details Both are whole stacks, not folded yet, with the same modules. A run of two frames
///          or more is shared if it reaches the bottom of either: a stack that was cut at the
///          most frames a sample takes ends higher up than another of the same place.
SONDE_CORE_EXPORT QJsonArray foldSharedFrames(const QJsonArray &frames, const QJsonArray &before,
                                              const QJsonArray &modules);

/// @brief @p frames, and below them the frames that @p before has under the run they share, if
///        @p frames was cut higher up: the stack to compare the next sample with, so that the
///        frames below the cut are given once (design 0149).
SONDE_CORE_EXPORT QJsonArray withFramesBelow(QJsonArray frames, const QJsonArray &before);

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

/// @brief Whether a thread with these @p frames (named, top first, not yet folded) waits with
///        none of the application's code on its stack: its topmost named frame blocks (a
///        condition, a lock, poll() and the like), and every frame is the code of Qt, Sonde or
///        the system, by its module in @p modules or, linked into the application, its name. A thread pool's thread waiting for a task, without Qt's
///        symbols to name QThreadPoolThread::run, is one (design 0200).
SONDE_CORE_EXPORT bool waitsInLibraries(const QJsonArray &frames, const QJsonArray &modules);

/// @brief Where a thread with these @p frames (top first, folded or not) is, as a line: its
///        topmost named frame in the application's own code, or else its topmost named frame;
///        empty if none is named (design 0200).
SONDE_CORE_EXPORT QString whereIn(const QJsonArray &frames, const QJsonArray &modules);

/// @brief @p threads, a stall's other threads, without the frames of those that are idle, as
///        a stall's data gives them unless asked for with "stacks": "full" (design 0200).
SONDE_CORE_EXPORT QJsonArray withoutIdleFrames(const QJsonArray &threads);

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
