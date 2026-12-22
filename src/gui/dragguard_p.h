#pragma once

/// @file dragguard_p.h
/// @brief Private: ends the wait for the real mouse that Qt begins a drag with on Windows
///        (design 0146), where Sonde's input would otherwise leave the application frozen.

#include <QtCore/QtClassHelperMacros>

#include <memory>

QT_BEGIN_NAMESPACE
class QWindow;
QT_END_NAMESPACE

namespace Sonde {

/// @brief While it lasts, frees the main thread from a drag that waits for the mouse.
///
/// On Qt's `windows` platform QDrag::exec() first waits for a WM_MOUSEMOVE, with neither
/// timers nor posted events meanwhile. Sonde's input makes none. So a thread watches a timer
/// of the main thread, and while that stands still posts a move with no button, which Qt
/// takes as a button released before the drag began: exec() returns without a drop. If the
/// main thread was busy with something else, the message is dropped before the application
/// sees it. On other platforms this does nothing.
class DragGuard
{
public:
    /// @brief Begins, for input that goes to @p window. On the main thread.
    explicit DragGuard(QWindow *window);
    /// @brief Ends.
    ~DragGuard();
    Q_DISABLE_COPY_MOVE(DragGuard)

    /// @brief Whether it found the main thread standing still, and posted. For the tests: a
    ///        drag may end by a move that Windows made, before the guard posts.
    bool acted() const;

private:
    class Private;
    std::unique_ptr<Private> d; ///< The thread and its state; null where nothing is done.
};

} // namespace Sonde
