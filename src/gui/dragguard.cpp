/// @file dragguard.cpp
/// @brief Private: Sonde::DragGuard (design 0146).

#include "dragguard_p.h"

#include <QtCore/QtGlobal>

#if defined(Q_OS_WIN)
#  include <QtCore/QAbstractNativeEventFilter>
#  include <QtCore/QCoreApplication>
#  include <QtCore/QObject>
#  include <QtCore/QPointer>
#  include <QtCore/QTimer>
#  include <QtGui/QGuiApplication>
#  include <QtGui/QWindow>
#  include <qt_windows.h>

#  include <atomic>
#  include <chrono>
#  include <condition_variable>
#  include <mutex>
#  include <thread>
#endif

namespace Sonde {

#if defined(Q_OS_WIN)

namespace {

using namespace std::chrono_literals;

/// @brief How often the main thread's timer counts.
constexpr std::chrono::milliseconds kBeat = 20ms;
/// @brief How often the guard's thread looks at the count.
constexpr std::chrono::milliseconds kLook = 25ms;
/// @brief How long the count stands still before the guard posts, and between two posts:
///        below the 250 ms that Sonde reports as a stall.
constexpr std::chrono::milliseconds kStill = 100ms;

/// @brief The position of the guard's messages, by which they are known: (-32767, -32767),
///        which is outside every screen.
constexpr LPARAM kMark = 0x80018001;

/// @brief Drops the guard's messages where Qt dispatches them. Qt's wait before a drag
///        doesn't ask the filters, so there they arrive.
class MarkFilter : public QObject, public QAbstractNativeEventFilter
{
public:
    /// @brief A filter that lasts as long as @p app.
    explicit MarkFilter(QCoreApplication *app) : QObject(app)
    {
        app->installNativeEventFilter(this);
    }

    /// @brief Whether @p message is one of the guard's.
    bool nativeEventFilter(const QByteArray & /*type*/, void *message,
                           qintptr * /*result*/) override
    {
        const auto *msg = static_cast<const MSG *>(message);
        return msg->message == WM_MOUSEMOVE && msg->lParam == kMark + 1;
    }
};

/// @brief Installs a MarkFilter, once for each application object. It stays: a message may
///        be left when the guard ends.
void installMarkFilter()
{
    static QPointer<MarkFilter> filter;
    if (!filter)
        filter = new MarkFilter(QCoreApplication::instance());
}

/// @brief Posts a move with no button where Qt's wait in @p thread would get it: that wait
///        takes only the messages of the window with the mouse capture or the focus. To
///        @p window if there is neither, as in the background: Qt then takes any window's.
/// @return Whether one was posted.
bool postMove(DWORD thread, HWND window)
{
    GUITHREADINFO info = { };
    info.cbSize = sizeof(info);
    if (!::GetGUIThreadInfo(thread, &info))
        info = { };
    bool posted = false;
    const auto post = [&posted](HWND to) {
        if (to && ::PostMessageW(to, WM_MOUSEMOVE, 0, kMark))
            posted = true;
    };
    post(info.hwndCapture);
    if (info.hwndFocus != info.hwndCapture)
        post(info.hwndFocus);
    if (!info.hwndCapture && !info.hwndFocus)
        post(window);
    return posted;
}

} // namespace

/// @brief The guard's thread, and what it shares with the main thread.
class DragGuard::Private
{
public:
    /// @brief Starts the timer and the thread.
    explicit Private(QWindow *window)
        : m_mainThread(::GetCurrentThreadId()),
          // A handle there already: winId() would make one.
          m_window(window && window->handle() ? reinterpret_cast<HWND>(window->winId()) : nullptr)
    {
        installMarkFilter();
        m_timer.setTimerType(Qt::PreciseTimer);
        QObject::connect(&m_timer, &QTimer::timeout, &m_timer, [this] { ++m_beats; });
        m_timer.start(kBeat);
        m_watcher = std::thread([this] { watch(); });
    }
    /// @brief Ends the thread.
    ~Private()
    {
        {
            const std::lock_guard lock(m_mutex);
            m_over = true;
        }
        m_wake.notify_one();
        m_watcher.join();
    }
    Q_DISABLE_COPY_MOVE(Private)

    /// @brief Whether a message was posted.
    bool acted() const { return m_acted; }

private:
    /// @brief The thread: posts while the count stands still, until the guard ends.
    void watch()
    {
        int seen = m_beats;
        auto since = std::chrono::steady_clock::now();
        std::unique_lock lock(m_mutex);
        while (!m_wake.wait_for(lock, kLook, [this] { return m_over; })) {
            const auto now = std::chrono::steady_clock::now();
            if (const int beats = m_beats; beats != seen) {
                seen = beats;
                since = now;
            } else if (now - since >= kStill) {
                if (postMove(m_mainThread, m_window))
                    m_acted = true;
                since = now;
            }
        }
    }

    const DWORD m_mainThread; ///< The thread it guards.
    const HWND m_window; ///< The window the input goes to.
    QTimer m_timer; ///< Counts on the main thread.
    std::atomic<int> m_beats{ 0 }; ///< The count.
    std::atomic<bool> m_acted{ false }; ///< Whether a message was posted.
    std::mutex m_mutex; ///< Guards m_over.
    std::condition_variable m_wake; ///< Wakes the thread at the end.
    bool m_over = false; ///< Whether it ends.
    std::thread m_watcher; ///< The thread; last, as it uses the rest.
};

DragGuard::DragGuard(QWindow *window)
{
    if (QGuiApplication::platformName() == QLatin1StringView("windows"))
        d = std::make_unique<Private>(window);
}

#else

/// @brief Nothing: only Windows needs the guard.
class DragGuard::Private
{
public:
    /// @brief Never.
    static bool acted() { return false; }
};

DragGuard::DragGuard(QWindow * /*window*/) { }

#endif

DragGuard::~DragGuard() = default;

bool DragGuard::acted() const
{
    return d && d->acted();
}

} // namespace Sonde
