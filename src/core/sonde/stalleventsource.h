#pragma once

/// @file stalleventsource.h
/// @brief Sonde::StallEventSource: events when the main thread was blocked.

#include <sonde/eventsource.h>

#include <chrono>
#include <functional>

namespace Sonde {

class StallEventSourcePrivate;

/// @brief Reports when the event loop of its thread was blocked, as events from source "stalls".
///
/// A timer ticks every 100 ms and measures how late each tick is. A tick more
/// than the threshold late means the thread did something else for that long
/// (a long computation, blocking I/O, a synchronous network call), or the
/// process was paused (in a debugger, or by the system). The event is emitted
/// once the thread is back, since nothing can be reported while it is
/// blocked; while it is blocked, Sonde itself can't answer either. So this is
/// the evidence afterwards that the UI froze, and for how long:
///
///     warning stalls: The main thread was blocked for about 1840 ms {"blockedMs": 1840}
///
/// While a server it was added to listens, a thread of Sonde's also takes samples of the
/// blocked thread's call stack during the stall, and the event carries them, so it says
/// where the thread was, not only that it was blocked (design 0016). Server::setStackSampling()
/// and the SONDE_STACK_SAMPLES environment variable turn that off.
///
/// installStandardTools() adds one with the default threshold.
class SONDE_CORE_EXPORT StallEventSource : public EventSource
{
    Q_OBJECT
public:
    /// @brief Starts watching the current thread; stalls longer than @p threshold are reported.
    explicit StallEventSource(std::chrono::milliseconds threshold = std::chrono::milliseconds(250),
                              QObject *parent = nullptr);
    /// @brief Stops watching.
    ~StallEventSource() override;

    /// @brief The shortest stall reported.
    std::chrono::milliseconds threshold() const;

    /// @brief Sets how long a stall lasts before it is also reported while it lasts, with
    ///        every thread's stack (design 0061): 2 s by default; 0 never.
    void setOngoingAfter(std::chrono::milliseconds after);
    /// @brief How long a stall lasts before it is reported while it lasts.
    std::chrono::milliseconds ongoingAfter() const;

    /// @brief Sets a check for "the application is in the background". The system may
    ///        delay a background application's timers on purpose (macOS App Nap, timer
    ///        coalescing), which looks like a block but isn't one. The stack samples tell
    ///        the two apart when there are any (design 0080); a stall without samples to go
    ///        by, seen while this returns true, is reported at info level, with a note.
    ///        installStandardTools() sets one from QGuiApplication::applicationState().
    void setBackgroundCheck(std::function<bool()> inBackground);

private:
    friend class StallEventSourcePrivate;
    PrivatePtr<StallEventSourcePrivate> d; ///< Implementation.
};

} // namespace Sonde
