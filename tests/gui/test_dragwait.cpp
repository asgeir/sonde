/// @file test_dragwait.cpp
/// @brief Drags on Qt's `windows` platform, whose QDrag::exec() waits for the real mouse
///        (design 0146). ctest runs them there on Windows; everywhere else they are skipped.

#include "dragguard_p.h"
#include "guifixture.h"

#include <QtCore/QMimeData>
#include <QtCore/QPointer>
#include <QtCore/QThread>
#include <QtCore/QTimer>
#include <QtGui/QDrag>
#include <QtGui/QMouseEvent>
#include <QtGui/QWindow>
#include <QtWidgets/QApplication>

#if defined(Q_OS_WIN)
#  include <qt_windows.h>
#endif

using namespace SondeTest;

namespace {

/// @brief A widget that starts a drag, or is slow, when Sonde's input reaches it.
class Source : public QWidget
{
public:
    /// @brief What it does.
    enum What {
        DragOnPress, ///< Starts a drag from the press.
        DragOnMove, ///< Starts one from each move with the button held.
        DragLater, ///< Starts one 100 ms after the first such move, from a timer.
        SlowOnMove, ///< Takes 400 ms over the first such move, and starts none.
        OnlyMakes, ///< Makes a QDrag on the press, and never runs it.
    };
    /// @brief A source in @p parent that does @p what.
    Source(QWidget *parent, What what) : QWidget(parent), m_what(what) { }
    int started = 0; ///< Drags started.
    int ended = 0; ///< Those whose exec() returned.
    int moves = 0; ///< Moves with the button held.

protected:
    /// @brief Counts, and acts.
    void mousePressEvent(QMouseEvent * /*e*/) override
    {
        if (m_what == DragOnPress)
            drag();
        if (m_what == OnlyMakes)
            new QDrag(this);
    }
    /// @brief Counts, and acts.
    void mouseMoveEvent(QMouseEvent *e) override
    {
        if (!(e->buttons() & Qt::LeftButton))
            return;
        ++moves;
        if (m_what == DragOnMove)
            drag();
        if (m_what == DragLater && moves == 1)
            QTimer::singleShot(100, this, [this] { drag(); });
        if (m_what == SlowOnMove && moves == 1)
            QThread::msleep(400);
    }

private:
    /// @brief Runs a drag, as an item view does.
    void drag()
    {
        ++started;
        auto *d = new QDrag(this);
        auto *mime = new QMimeData;
        mime->setText(QStringLiteral("dragged"));
        d->setMimeData(mime);
        d->exec(Qt::CopyAction);
        ++ended;
    }

    What m_what; ///< What it does.
};

/// @brief Counts the mouse moves of a window that are far outside every screen: the guard's
///        messages, if Qt ever delivers one.
class StrayMoves : public QObject
{
public:
    /// @brief Watches the whole application.
    StrayMoves() { QCoreApplication::instance()->installEventFilter(this); }
    int seen = 0; ///< How many.

    /// @brief Counts.
    bool eventFilter(QObject * /*watched*/, QEvent *event) override
    {
        if (event->type() == QEvent::MouseMove
            && static_cast<QMouseEvent *>(event)->globalPosition().x() < -20'000) {
            ++seen;
        }
        return false;
    }
};

/// @brief A window with a Source on the left.
class DragWait : public GuiTest
{
protected:
    /// @brief Skips where a drag doesn't wait for the mouse.
    void SetUp() override
    {
        GuiTest::SetUp();
        if (QGuiApplication::platformName() != QLatin1StringView("windows"))
            GTEST_SKIP() << "only the windows platform waits; ctest runs this there on Windows";
    }

    /// @brief The window is enough.
    bool withQuick() const override { return false; }

    /// @brief Shows the window, active, with a source that does @p what.
    void show(Source::What what)
    {
        m_window.resize(300, 100);
        m_source = new Source(&m_window, what);
        m_source->setObjectName(QStringLiteral("dragSource"));
        m_source->setGeometry(0, 0, 100, 100);
        auto *other = new QPushButton(QStringLiteral("Other"), &m_window);
        other->setObjectName(QStringLiteral("other"));
        other->setGeometry(200, 0, 100, 100);
        QObject::connect(other, &QPushButton::clicked, &m_window, [this] { ++m_clicks; });
        m_window.show();
        ASSERT_TRUE(QTest::qWaitForWindowExposed(&m_window));
        m_window.activateWindow();
        ASSERT_TRUE(QTest::qWaitForWindowActive(&m_window));
    }

    /// @brief Drags from the source to the other button, holding @p holdMs on the way.
    QJsonObject dragAcross(int holdMs = 0)
    {
        QJsonObject args{ { QStringLiteral("object"), QStringLiteral("dragSource") },
                          { QStringLiteral("toX"), 250 },
                          { QStringLiteral("toY"), 50 } };
        if (holdMs > 0) {
            args.insert(QStringLiteral("via"),
                        QJsonArray{ QJsonObject{ { QStringLiteral("x"), 80 },
                                                 { QStringLiteral("y"), 50 },
                                                 { QStringLiteral("holdMs"), holdMs } } });
        }
        return call(QStringLiteral("input_drag"), args);
    }

    /// @brief Checks that @p reply says the one drag ended, and that the application
    ///        goes on: its button takes the next click.
    void expectEnded(const QJsonObject &reply)
    {
        const QString t = resultText(reply);
        EXPECT_EQ(m_source->started, 1) << t.toStdString();
        EXPECT_EQ(m_source->ended, 1) << t.toStdString();
        EXPECT_TRUE(t.contains(QStringLiteral("The application started a drag (QDrag); it "
                                              "ended without a drop: on Windows")))
                << t.toStdString();
        EXPECT_EQ(QGuiApplication::mouseButtons(), Qt::NoButton);
        const QJsonObject next = call(QStringLiteral("input_click"),
                                      { { QStringLiteral("object"), QStringLiteral("other") } });
        EXPECT_EQ(m_clicks, 1) << resultText(next).toStdString();
        EXPECT_EQ(m_stray.seen, 0);
    }

    /// @brief Checks expectEnded(), and that the drag's call failed and has the field.
    void expectDragEnded(const QJsonObject &reply)
    {
        const std::string t = resultText(reply).toStdString();
        EXPECT_TRUE(reply.value(QStringLiteral("isError")).toBool()) << t;
        const QJsonObject fields = reply.value(QStringLiteral("structuredContent"))
                                           .toObject()
                                           .value(QStringLiteral("drag"))
                                           .toObject();
        EXPECT_TRUE(fields.value(QStringLiteral("started")).toBool()) << t;
        EXPECT_EQ(fields.value(QStringLiteral("ended")).toString(), QStringLiteral("platform"))
                << t;
        expectEnded(reply);
    }

    StrayMoves m_stray; ///< The guard's messages that Qt delivered.
    QWidget m_window; ///< The window.
    QPointer<Source> m_source; ///< What the input goes to.
    int m_clicks = 0; ///< Clicks on the other button.
};

} // namespace

TEST_F(DragWait, ADragFromThePressIsEnded)
{
    show(Source::DragOnPress);
    expectDragEnded(dragAcross());
}

TEST_F(DragWait, ADragFromAMoveIsEnded)
{
    show(Source::DragOnMove);
    expectDragEnded(dragAcross());
}

TEST_F(DragWait, ADragFromATimerIsEnded)
{
    show(Source::DragLater);
    expectDragEnded(dragAcross(500));
}

TEST_F(DragWait, ADragWithoutTheFocusIsEnded)
{
    show(Source::DragOnMove);
#if defined(Q_OS_WIN)
    // As in the background: Qt then waits on every window of the thread.
    ::SetFocus(nullptr);
#endif
    expectDragEnded(dragAcross());
}

TEST_F(DragWait, AClickThatStartsADragIsAnswered)
{
    show(Source::DragOnPress);
    const QJsonObject r = call(QStringLiteral("input_click"),
                               { { QStringLiteral("object"), QStringLiteral("dragSource") } });
    EXPECT_FALSE(r.value(QStringLiteral("isError")).toBool()) << resultText(r).toStdString();
    EXPECT_TRUE(resultText(r).startsWith(QStringLiteral("Clicked at")))
            << resultText(r).toStdString();
    expectEnded(r);
}

TEST_F(DragWait, ASlowHandlerSeesNothingOfTheGuard)
{
    show(Source::SlowOnMove);
    const QJsonObject r = dragAcross();
    EXPECT_FALSE(r.value(QStringLiteral("isError")).toBool()) << resultText(r).toStdString();
    EXPECT_TRUE(resultText(r).contains(QStringLiteral("No QDrag started")))
            << resultText(r).toStdString();
    EXPECT_EQ(m_source->moves, 10);
    // The guard posts nothing to a thread that is only busy.
    const Sonde::DragGuard guard(m_window.windowHandle(), [] { return false; });
    QThread::msleep(400);
    EXPECT_FALSE(guard.acted());
#if defined(Q_OS_WIN)
    // And one of its messages that comes too late is dropped.
    ASSERT_TRUE(::PostMessageW(reinterpret_cast<HWND>(m_window.winId()), WM_MOUSEMOVE, 0,
                               static_cast<LPARAM>(0x80018001)));
#endif
    QTest::qWait(100);
    EXPECT_EQ(m_stray.seen, 0);
}

TEST_F(DragWait, AGuardEndsOnceTheCallIsAnswered)
{
    show(Source::SlowOnMove);
    bool answered = false;
    const Sonde::DragGuard guard(m_window.windowHandle(), [&answered] { return answered; });
    QTest::qWait(300);
    EXPECT_TRUE(guard.watching());
    answered = true;
    // As in a dialog that the input opened, where a person may drag.
    EXPECT_TRUE(QTest::qWaitFor([&guard] { return !guard.watching(); }));
}

TEST_F(DragWait, ADragThatIsOnlyMadeIsNoError)
{
    show(Source::OnlyMakes);
    const QJsonObject clicked =
            call(QStringLiteral("input_click"),
                 { { QStringLiteral("object"), QStringLiteral("dragSource") } });
    EXPECT_FALSE(resultText(clicked).contains(QStringLiteral("started a drag")))
            << resultText(clicked).toStdString();
    const QJsonObject r = dragAcross();
    EXPECT_FALSE(r.value(QStringLiteral("isError")).toBool()) << resultText(r).toStdString();
}
