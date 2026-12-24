#pragma once

// A person at the mouse and keyboard, for tests of the recorders (designs 0035, 0049, 0055).
//
// Qt's own input entry points, called directly: to Qt that is the same as a real mouse and
// keyboard (spontaneous events), unlike the input tools' events, which recorders leave out.
// qt_handleMouseEvent and qt_handleKeyEvent are declared by QtTest.

#include <QtCore/QPoint>
#include <QtGui/QWindow>
#include <QtTest/QTest>
#include <QtWidgets/QWidget>

#include <optional>

namespace SondeTest {

/// @brief A person at the mouse and keyboard, for the recorder.
class Person
{
public:
    /// @brief Clicks @p w at @p at (its centre by default), as a mouse would.
    void click(QWidget *w, std::optional<QPoint> at = std::nullopt)
    {
        m_time += 1000; // well past the double-click interval: a click of its own
        QWindow *window = w->window()->windowHandle();
        const QPointF pos = w->mapTo(w->window(), at.value_or(w->rect().center()));
        send(window, pos, QEvent::MouseButtonPress);
        send(window, pos, QEvent::MouseButtonRelease);
    }
    /// @brief Clicks at @p pos in @p window.
    void click(QWindow *window, const QPointF &pos)
    {
        m_time += 1000;
        send(window, pos, QEvent::MouseButtonPress);
        send(window, pos, QEvent::MouseButtonRelease);
    }
    /// @brief Drags from @p from to @p to in @p window, in ten moves.
    void drag(QWindow *window, const QPointF &from, const QPointF &to)
    {
        constexpr int kMoves = 10;
        m_time += 1000;
        send(window, from, QEvent::MouseButtonPress);
        for (int i = 1; i <= kMoves; ++i)
            send(window, from + (to - from) * i / kMoves, QEvent::MouseMove);
        send(window, to, QEvent::MouseButtonRelease);
    }
    /// @brief Clicks @p w twice in quick succession, as a double-click.
    void doubleClick(QWidget *w)
    {
        click(w);
        QWindow *window = w->window()->windowHandle();
        const QPointF pos = w->mapTo(w->window(), w->rect().center());
        send(window, pos, QEvent::MouseButtonPress);
        send(window, pos, QEvent::MouseButtonRelease);
    }
    /// @brief Types @p text into whatever has focus in @p w's window.
    void type(QWidget *w, const QString &text)
    {
        for (const QChar c : text) {
            key(w, QEvent::KeyPress, c.unicode(), Qt::NoModifier, c);
            key(w, QEvent::KeyRelease, c.unicode(), Qt::NoModifier, c);
        }
    }
    /// @brief Presses @p k with @p mods.
    void press(QWidget *w, int k, Qt::KeyboardModifiers mods = Qt::NoModifier)
    {
        key(w, QEvent::KeyPress, k, mods, { });
        key(w, QEvent::KeyRelease, k, mods, { });
    }
    /// @brief Types @p c with @p mods held, as AltGr (Ctrl+Alt on Windows) or Option (Alt
    ///        on macOS) type characters such as @ on many layouts.
    void typeWith(QWidget *w, QChar c, Qt::KeyboardModifiers mods)
    {
        key(w, QEvent::KeyPress, c.unicode(), mods, c);
        key(w, QEvent::KeyRelease, c.unicode(), mods, c);
    }

private:
    /// @brief Sends one left-button event of @p type at @p pos.
    void send(QWindow *window, const QPointF &pos, QEvent::Type type)
    {
        const Qt::MouseButtons state =
                type == QEvent::MouseButtonRelease ? Qt::MouseButtons() : Qt::LeftButton;
        qt_handleMouseEvent(window, pos, window->mapToGlobal(pos), state,
                            type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton, type,
                            Qt::NoModifier, m_time += 100);
    }
    /// @brief Sends one key event to @p w's window.
    static void key(QWidget *w, QEvent::Type type, int k, Qt::KeyboardModifiers mods,
                    const QString &text)
    {
        qt_handleKeyEvent(w->window()->windowHandle(), type, k, mods, text, false, 1);
    }
    /// @brief Event timestamps: 100 ms apart, 1 s between clicks. A real mouse's count from
    ///        when the machine started, far above the input tools' own clock, which counts
    ///        from the first tool call; starting low, a click here could land within the
    ///        double-click interval after a tool's and count as its second click.
    int m_time = 1'000'000'000;
};

} // namespace SondeTest
