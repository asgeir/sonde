// Mouse and keyboard injection tools.

#include "guifixture.h"
#include "inputtools_p.h"

#include <sonde/objecttree.h>

#include <QtCore/QElapsedTimer>
#include <QtCore/QMimeData>
#include <QtCore/QPointer>
#include <QtCore/QTimer>
#include <QtGui/QAction>
#include <QtGui/QDrag>
#include <QtGui/QMouseEvent>
#include <QtGui/QStyleHints>
#include <QtGui/QWheelEvent>
#include <QtGui/QWindow>
#include <QtWidgets/QApplication>
#include <QtQml/QQmlComponent>
#include <QtQuick/QQuickItem>
#include <QtQuick/QQuickWindow>
#include <QtWidgets/QDialog>
#include <QtWidgets/QGraphicsProxyWidget>
#include <QtWidgets/QGraphicsScene>
#include <QtWidgets/QGraphicsView>
#include <QtWidgets/QLayout>
#include <QtWidgets/QMenu>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QRadioButton>
#include <QtWidgets/QScrollBar>
#include <QtGui/QStandardItemModel>
#include <QtWidgets/QHeaderView>
#include <QtWidgets/QTabBar>
#include <QtWidgets/QTableView>

#if !defined(Q_OS_WIN)
#  include <dlfcn.h>
#endif

using namespace Sonde;
using namespace SondeTest;

namespace {

/// @brief Window coordinates of a widget's center.
QJsonObject centerOf(const QWidget *w)
{
    const QPoint p = w->mapTo(w->window(), w->rect().center());
    return { { QStringLiteral("window"), w->window()->objectName() },
             { QStringLiteral("x"), p.x() },
             { QStringLiteral("y"), p.y() } };
}

} // namespace

TEST_F(GuiTest, ClickByObjectAndCoordinates)
{
    const QString t =
            text(QStringLiteral("input_click"),
                 { { QStringLiteral("object"), QStringLiteral("QPushButton[text=Press]") },
                   { QStringLiteral("settleMs"), 0 } });
    EXPECT_EQ(buttonClicks, 1);
    EXPECT_TRUE(t.startsWith(QStringLiteral("Clicked at"))) << t.toStdString();
    EXPECT_TRUE(t.contains(QStringLiteral("QPushButton#button")));

    text(QStringLiteral("input_click"), centerOf(button));
    EXPECT_EQ(buttonClicks, 2);

    // Offset inside the object.
    text(QStringLiteral("input_click"),
         { { QStringLiteral("object"), QStringLiteral("button") },
           { QStringLiteral("x"), 3 },
           { QStringLiteral("y"), 3 } });
    EXPECT_EQ(buttonClicks, 3);

    // QCheckBox only reacts to its indicator/label, so click near the left edge.
    text(QStringLiteral("input_click"),
         { { QStringLiteral("object"), QStringLiteral("check") },
           { QStringLiteral("x"), 8 },
           { QStringLiteral("y"), check->height() / 2 } });
    EXPECT_TRUE(check->isChecked());
}

TEST_F(GuiTest, ACheckBoxClickedByObjectIsToggled)
{
    // A QCheckBox wider than its label ignores a click past the label's end, where its
    // centre is; given only the object, input_click clicks its box and label instead.
    check->setMinimumWidth(400);
    auto *radio = new QRadioButton(QStringLiteral("Loud"), form.get());
    radio->setObjectName(QStringLiteral("radio"));
    radio->setMinimumWidth(400);
    form->layout()->addWidget(radio);
    radio->show();
    QCoreApplication::processEvents();
    ASSERT_GT(check->width(), 300);
    ASSERT_FALSE(check->isChecked());

    const QString t = text(QStringLiteral("input_click"),
                           { { QStringLiteral("object"), QStringLiteral("check") },
                             { QStringLiteral("settleMs"), 0 } });
    EXPECT_TRUE(check->isChecked()) << t.toStdString();
    text(QStringLiteral("input_click"),
         { { QStringLiteral("object"), QStringLiteral("check") },
           { QStringLiteral("settleMs"), 0 } });
    EXPECT_FALSE(check->isChecked());

    text(QStringLiteral("input_click"),
         { { QStringLiteral("object"), QStringLiteral("radio") },
           { QStringLiteral("settleMs"), 0 } });
    EXPECT_TRUE(radio->isChecked());

    // Given coordinates, they are used as they are: past the label, nothing happens.
    text(QStringLiteral("input_click"),
         { { QStringLiteral("object"), QStringLiteral("check") },
           { QStringLiteral("x"), check->width() - 5 },
           { QStringLiteral("y"), check->height() / 2 },
           { QStringLiteral("settleMs"), 0 } });
    EXPECT_FALSE(check->isChecked());
}

TEST_F(GuiTest, AQuickCheckBoxClickedByObjectIsToggled)
{
    // Qt Quick Controls take a click anywhere on the control: the centre works as it is.
    QQmlComponent component(&engine);
    component.setData("import QtQuick.Controls\n"
                      "CheckBox { objectName: 'quickCheck'; text: 'Shout'; width: 400 }",
                      QUrl());
    const std::unique_ptr<QObject> item(component.create());
    if (!item) {
        GTEST_SKIP() << "QtQuick.Controls is not installed: "
                     << component.errorString().toStdString();
    }
    qobject_cast<QQuickItem *>(item.get())->setParentItem(quick->contentItem());
    text(QStringLiteral("input_click"),
         { { QStringLiteral("object"), QStringLiteral("quickCheck") },
           { QStringLiteral("settleMs"), 0 } });
    EXPECT_TRUE(item->property("checked").toBool());
}

TEST_F(GuiTest, DoubleTripleRightAndModifierClicks)
{
    edit->setText(QStringLiteral("alpha beta"));
    QJsonObject args = centerOf(edit);
    args.insert(QStringLiteral("count"), 2);
    EXPECT_TRUE(
            text(QStringLiteral("input_click"), args).startsWith(QStringLiteral("Double-clicked")));
    EXPECT_FALSE(edit->selectedText().isEmpty());

    args.insert(QStringLiteral("count"), 3);
    EXPECT_TRUE(
            text(QStringLiteral("input_click"), args).startsWith(QStringLiteral("Triple-clicked")));

    for (const char *b : { "right", "middle", "back", "forward" }) {
        QJsonObject a = centerOf(list);
        a.insert(QStringLiteral("button"), QString::fromLatin1(b));
        a.insert(QStringLiteral("settleMs"), 0);
        EXPECT_FALSE(fails(QStringLiteral("input_click"), a)) << b;
    }
    QJsonObject mod = centerOf(list);
    mod.insert(QStringLiteral("modifiers"),
               QJsonArray{ QStringLiteral("shift"), QStringLiteral("ctrl"),
                           QStringLiteral("control"), QStringLiteral("alt"),
                           QStringLiteral("meta") });
    EXPECT_FALSE(fails(QStringLiteral("input_click"), mod));
}

TEST_F(GuiTest, TargetErrors)
{
    EXPECT_TRUE(fails(QStringLiteral("input_click"), { }));
    EXPECT_TRUE(fails(QStringLiteral("input_click"), { { QStringLiteral("x"), 1 } }));
    EXPECT_TRUE(fails(QStringLiteral("input_click"),
                      { { QStringLiteral("object"), QStringLiteral("nobody") } }));
    EXPECT_TRUE(fails(QStringLiteral("input_click"),
                      { { QStringLiteral("object"), QStringLiteral("hiddenLabel") } }));
    EXPECT_TRUE(fails(QStringLiteral("input_click"),
                      { { QStringLiteral("window"), QStringLiteral("nope") },
                        { QStringLiteral("x"), 1 },
                        { QStringLiteral("y"), 1 } }));
    const QString outside = text(QStringLiteral("input_click"),
                                 { { QStringLiteral("window"), QStringLiteral("form") },
                                   { QStringLiteral("x"), 5000 },
                                   { QStringLiteral("y"), 1 } });
    EXPECT_TRUE(outside.contains(QStringLiteral("outside")));
    QJsonObject bad = centerOf(button);
    bad.insert(QStringLiteral("button"), QStringLiteral("left"));
    EXPECT_FALSE(fails(QStringLiteral("input_click"), bad));

    // A window that is not visible.
    QWidget hidden;
    hidden.setObjectName(QStringLiteral("hiddenWin"));
    hidden.resize(50, 50);
    hidden.winId();
    EXPECT_TRUE(text(QStringLiteral("input_click"),
                     { { QStringLiteral("window"), ObjectTree::idFor(hidden.windowHandle()) },
                       { QStringLiteral("x"), 1 },
                       { QStringLiteral("y"), 1 } })
                        .contains(QStringLiteral("not visible")));
}

// Design 0092: the far edges are a pixel past the window's content.
TEST_F(GuiTest, APointOnTheFarEdgeIsOutside)
{
    const QSize size = form->windowHandle()->size();
    for (const QJsonObject &at :
         { QJsonObject{ { QStringLiteral("x"), size.width() }, { QStringLiteral("y"), 1 } },
           QJsonObject{ { QStringLiteral("x"), 1 }, { QStringLiteral("y"), size.height() } } }) {
        QJsonObject args = at;
        args.insert(QStringLiteral("window"), QStringLiteral("form"));
        EXPECT_TRUE(text(QStringLiteral("input_click"), args).contains(QStringLiteral("outside")));
    }
    EXPECT_FALSE(fails(QStringLiteral("input_click"),
                       { { QStringLiteral("window"), QStringLiteral("form") },
                         { QStringLiteral("x"), size.width() - 1 },
                         { QStringLiteral("y"), size.height() - 1 },
                         { QStringLiteral("settleMs"), 0 } }));
}

// Design 0092: a tool's modifiers don't stay in QGuiApplication::keyboardModifiers().
TEST_F(GuiTest, ModifiersDoNotOutlastTheTool)
{
    QJsonObject click = centerOf(list);
    click.insert(QStringLiteral("modifiers"), QJsonArray{ QStringLiteral("ctrl") });
    click.insert(QStringLiteral("settleMs"), 0);
    ASSERT_FALSE(fails(QStringLiteral("input_click"), click));
    EXPECT_EQ(QGuiApplication::keyboardModifiers(), Qt::NoModifier);

    QJsonObject move = centerOf(edit);
    move.insert(QStringLiteral("modifiers"), QJsonArray{ QStringLiteral("shift") });
    ASSERT_FALSE(fails(QStringLiteral("input_move"), move));
    EXPECT_EQ(QGuiApplication::keyboardModifiers(), Qt::NoModifier);

    edit->setFocus();
    ASSERT_FALSE(fails(QStringLiteral("input_text"),
                       { { QStringLiteral("object"), QStringLiteral("edit") },
                         { QStringLiteral("text"), QStringLiteral("Ab") } }));
    ASSERT_FALSE(fails(QStringLiteral("input_text"),
                       { { QStringLiteral("object"), QStringLiteral("edit") },
                         { QStringLiteral("text"), QStringLiteral("aB") } }));
    EXPECT_EQ(QGuiApplication::keyboardModifiers(), Qt::NoModifier);
    EXPECT_TRUE(edit->text().endsWith(QStringLiteral("AbaB"))) << edit->text().toStdString();
}

TEST_F(GuiTest, MoveDragAndScroll)
{
    QString t = text(QStringLiteral("input_move"),
                     { { QStringLiteral("object"), QStringLiteral("check") } });
    EXPECT_TRUE(t.contains(QStringLiteral("over"))) << t.toStdString();
    EXPECT_TRUE(fails(QStringLiteral("input_move"),
                      { { QStringLiteral("object"), QStringLiteral("nobody") } }));

    t = text(QStringLiteral("input_drag"),
             { { QStringLiteral("object"), QStringLiteral("slider") },
               { QStringLiteral("x"), 2 },
               { QStringLiteral("y"), slider->height() / 2 },
               { QStringLiteral("toObject"), QStringLiteral("slider") },
               { QStringLiteral("toX"), slider->width() - 2 },
               { QStringLiteral("toY"), slider->height() / 2 },
               { QStringLiteral("steps"), 5 } });
    EXPECT_TRUE(t.startsWith(QStringLiteral("Dragged"))) << t.toStdString();
    EXPECT_GT(slider->value(), 80);

    EXPECT_TRUE(fails(QStringLiteral("input_drag"),
                      { { QStringLiteral("object"), QStringLiteral("nobody") },
                        { QStringLiteral("toX"), 1 },
                        { QStringLiteral("toY"), 1 } }));
    EXPECT_TRUE(fails(QStringLiteral("input_drag"),
                      { { QStringLiteral("object"), QStringLiteral("slider") } }));
    EXPECT_TRUE(fails(QStringLiteral("input_drag"),
                      { { QStringLiteral("object"), QStringLiteral("slider") },
                        { QStringLiteral("toObject"), QStringLiteral("box") } }));
    EXPECT_FALSE(fails(QStringLiteral("input_drag"),
                       { { QStringLiteral("object"), QStringLiteral("slider") },
                         { QStringLiteral("toObject"), QStringLiteral("check") },
                         { QStringLiteral("button"), QStringLiteral("right") } }));

    const int before = list->verticalScrollBar()->value();
    t = text(QStringLiteral("input_scroll"),
             { { QStringLiteral("object"), QStringLiteral("list") },
               { QStringLiteral("deltaY"), 3 } });
    EXPECT_TRUE(t.startsWith(QStringLiteral("Scrolled"))) << t.toStdString();
    EXPECT_GT(list->verticalScrollBar()->value(), before);
    EXPECT_TRUE(fails(QStringLiteral("input_scroll"),
                      { { QStringLiteral("object"), QStringLiteral("list") } }));
    const QString huge = text(QStringLiteral("input_scroll"),
                              { { QStringLiteral("object"), QStringLiteral("list") },
                                { QStringLiteral("deltaY"), 1e300 } });
    EXPECT_TRUE(huge.contains(QStringLiteral("between -1000 and 1000"))) << huge.toStdString();
    EXPECT_TRUE(fails(QStringLiteral("input_scroll"),
                      { { QStringLiteral("object"), QStringLiteral("nobody") },
                        { QStringLiteral("deltaY"), 1 } }));
}

TEST_F(GuiTest, InvalidButtons)
{
    // The schema enum rejects unknown buttons before the handler runs.
    QJsonObject a = centerOf(button);
    a.insert(QStringLiteral("button"), QStringLiteral("fourth"));
    EXPECT_TRUE(
            text(QStringLiteral("input_click"), a).contains(QStringLiteral("Invalid arguments")));
}

TEST_F(GuiTest, KeyboardToolsSayWhetherFocusMoved)
{
    // A key that moves nothing says so, and one that does names both ends (design 0099).
    QJsonObject r = call(QStringLiteral("input_keys"),
                         { { QStringLiteral("object"), QStringLiteral("edit") },
                           { QStringLiteral("keys"), QStringLiteral("End") },
                           { QStringLiteral("settleMs"), 0 } });
    QString t = resultText(r);
    EXPECT_TRUE(t.contains(QStringLiteral("Focus: unchanged, ") + ObjectTree::idFor(edit)))
            << t.toStdString();
    QJsonObject structured = r.value(QStringLiteral("structuredContent")).toObject();
    EXPECT_EQ(structured.value(QStringLiteral("focusBefore")).toString(), ObjectTree::idFor(edit));
    EXPECT_EQ(structured.value(QStringLiteral("focusAfter")).toString(), ObjectTree::idFor(edit));

    r = call(QStringLiteral("input_keys"),
             { { QStringLiteral("keys"), QStringLiteral("Tab") },
               { QStringLiteral("settleMs"), 0 } });
    t = resultText(r);
    QWidget *const next = QApplication::focusWidget();
    ASSERT_NE(next, edit) << t.toStdString();
    EXPECT_TRUE(t.contains(QStringLiteral("Focus: ") + ObjectTree::describeBrief(edit)
                           + QStringLiteral(" -> ") + ObjectTree::idFor(next)))
            << t.toStdString();
    structured = r.value(QStringLiteral("structuredContent")).toObject();
    EXPECT_EQ(structured.value(QStringLiteral("focusBefore")).toString(), ObjectTree::idFor(edit));
    EXPECT_EQ(structured.value(QStringLiteral("focusAfter")).toString(), ObjectTree::idFor(next));

    // Typing into an object moves focus to it first, and says so: before is where focus was
    // until then.
    r = call(QStringLiteral("input_text"),
             { { QStringLiteral("object"), QStringLiteral("edit") },
               { QStringLiteral("text"), QStringLiteral("x") },
               { QStringLiteral("settleMs"), 0 } });
    t = resultText(r);
    EXPECT_TRUE(t.contains(QStringLiteral("Focus: ") + ObjectTree::describeBrief(next)
                           + QStringLiteral(" -> ") + ObjectTree::idFor(edit)))
            << t.toStdString();
}

TEST_F(GuiTest, KeyPressAndShortcuts)
{
    edit->clear();
    QString t = text(QStringLiteral("input_keys"),
                     { { QStringLiteral("object"), QStringLiteral("edit") },
                       { QStringLiteral("keys"), QStringLiteral("A") } });
    EXPECT_TRUE(t.contains(QStringLiteral("Focus: ")));
    text(QStringLiteral("input_keys"), { { QStringLiteral("keys"), QStringLiteral("Shift+B") } });
    text(QStringLiteral("input_keys"), { { QStringLiteral("keys"), QStringLiteral("Space") } });
    text(QStringLiteral("input_keys"), { { QStringLiteral("keys"), QStringLiteral("1") } });
    text(QStringLiteral("input_keys"), { { QStringLiteral("keys"), QStringLiteral("é") } });
    EXPECT_EQ(edit->text(), QStringLiteral("aB 1é"));

    t = text(QStringLiteral("input_keys"),
             { { QStringLiteral("keys"), QStringLiteral("Backspace") },
               { QStringLiteral("repeat"), 2 } });
    EXPECT_TRUE(t.contains(QStringLiteral(" x2")));
    EXPECT_EQ(edit->text(), QStringLiteral("aB "));

    text(QStringLiteral("input_keys"),
         { { QStringLiteral("keys"), QStringLiteral("Ctrl+K, Ctrl+K") } });
    EXPECT_EQ(shortcutHits, 2);
    text(QStringLiteral("input_keys"), { { QStringLiteral("keys"), QStringLiteral("Return") } });
    text(QStringLiteral("input_keys"), { { QStringLiteral("keys"), QStringLiteral("Tab") } });
    text(QStringLiteral("input_keys"), { { QStringLiteral("keys"), QStringLiteral("F5") } });
    text(QStringLiteral("input_keys"),
         { { QStringLiteral("window"), QStringLiteral("form") },
           { QStringLiteral("keys"), QStringLiteral("Ctrl+Alt+Meta+Shift+X") } });

    EXPECT_TRUE(fails(QStringLiteral("input_keys"),
                      { { QStringLiteral("keys"), QStringLiteral("Ctrl+Banana+") } }));
    EXPECT_TRUE(fails(QStringLiteral("input_keys"),
                      { { QStringLiteral("keys"), QStringLiteral("A") },
                        { QStringLiteral("object"), QStringLiteral("nobody") } }));
    EXPECT_TRUE(fails(QStringLiteral("input_keys"),
                      { { QStringLiteral("keys"), QStringLiteral("A") },
                        { QStringLiteral("object"), QStringLiteral("hiddenLabel") } }));
    EXPECT_TRUE(fails(QStringLiteral("input_keys"),
                      { { QStringLiteral("keys"), QStringLiteral("A") },
                        { QStringLiteral("window"), QStringLiteral("nope") } }));
}

/// @brief Logs the keys it gets, a press as the key and a release as its negative, and the
///        modifiers of its last mouse press.
class KeyPad : public QWidget
{
public:
    QList<int> keys; ///< +key pressed, -key released.
    Qt::KeyboardModifiers pressModifiers; ///< Of the last mouse press.

protected:
    /// @brief Logs the key pressed.
    void keyPressEvent(QKeyEvent *e) override { keys << e->key(); }
    /// @brief Logs the key let go.
    void keyReleaseEvent(QKeyEvent *e) override { keys << -e->key(); }
    /// @brief Notes the press's modifiers.
    void mousePressEvent(QMouseEvent *e) override { pressModifiers = e->modifiers(); }
};

TEST_F(GuiTest, KeysHeldDownStayDownUntilLetGo)
{
    // Design 0163: two keys at once, left down across calls, and let go.
    KeyPad pad;
    pad.setObjectName(QStringLiteral("keypad"));
    pad.setFocusPolicy(Qt::StrongFocus);
    pad.resize(120, 80);
    pad.show();
    pad.activateWindow();
    ASSERT_TRUE(QTest::qWaitForWindowActive(&pad, 2000));
    pad.setFocus();
    const QJsonObject inPad{ { QStringLiteral("window"), QStringLiteral("keypad") } };
    const auto with = [&inPad](QJsonObject more) {
        for (auto it = inPad.begin(); it != inPad.end(); ++it)
            more.insert(it.key(), it.value());
        return more;
    };

    QString t = text(QStringLiteral("input_keys"),
                     with({ { QStringLiteral("keys"), QStringLiteral("W+D") },
                            { QStringLiteral("hold"), true } }));
    EXPECT_TRUE(t.startsWith(QStringLiteral("Held W+D in "))) << t.toStdString();
    EXPECT_TRUE(t.contains(QStringLiteral("Keys still held: W, D (input_keys with release lets "
                                          "go).")))
            << t.toStdString();
    EXPECT_EQ(pad.keys, (QList<int>{ Qt::Key_W, Qt::Key_D }));
    bool listed = false;
    const QJsonArray windows = call(QStringLiteral("window_list"))
                                       .value(QStringLiteral("structuredContent"))
                                       .toObject()
                                       .value(QStringLiteral("windows"))
                                       .toArray();
    for (const auto &v : windows) {
        if (v.toObject().value(QStringLiteral("objectName")) == QLatin1String("keypad")) {
            listed = v.toObject().value(QStringLiteral("held"))
                    == QJsonArray{ QStringLiteral("W"), QStringLiteral("D") };
        }
    }
    EXPECT_TRUE(listed);

    // A held Shift is in a click's modifiers, and outlasts it.
    text(QStringLiteral("input_keys"),
         with({ { QStringLiteral("keys"), QStringLiteral("Shift") },
                { QStringLiteral("hold"), true } }));
    t = text(QStringLiteral("input_click"),
             with({ { QStringLiteral("x"), 20 }, { QStringLiteral("y"), 20 } }));
    EXPECT_TRUE(pad.pressModifiers.testFlag(Qt::ShiftModifier));
    EXPECT_EQ(QGuiApplication::keyboardModifiers(), Qt::ShiftModifier);
    EXPECT_TRUE(t.contains(QStringLiteral("Keys still held: W, D, Shift"))) << t.toStdString();

    // Letting go of one, then of one that isn't held, then of the rest, last first.
    pad.keys.clear();
    t = text(QStringLiteral("input_keys"),
             with({ { QStringLiteral("keys"), QStringLiteral("W") },
                    { QStringLiteral("release"), true } }));
    EXPECT_EQ(pad.keys, (QList<int>{ -Qt::Key_W }));
    EXPECT_TRUE(t.contains(QStringLiteral("Keys still held: D, Shift"))) << t.toStdString();
    const QJsonObject r = call(QStringLiteral("input_keys"),
                               with({ { QStringLiteral("keys"), QStringLiteral("Q") },
                                      { QStringLiteral("release"), true } }));
    EXPECT_TRUE(r.value(QStringLiteral("isError")).toBool());
    EXPECT_TRUE(QJsonDocument(r).toJson().contains("'Q' isn't held: D, Shift are"));
    pad.keys.clear();
    t = text(QStringLiteral("input_keys"), { { QStringLiteral("release"), true } });
    EXPECT_TRUE(t.startsWith(QStringLiteral("Released D, Shift in "))) << t.toStdString();
    EXPECT_EQ(pad.keys, (QList<int>{ -Qt::Key_Shift, -Qt::Key_D }));
    EXPECT_EQ(QGuiApplication::keyboardModifiers(), Qt::NoModifier);

    // Several keys pressed at once, and a chord of several keys has no dry run.
    pad.keys.clear();
    text(QStringLiteral("input_keys"), with({ { QStringLiteral("keys"), QStringLiteral("A+S") } }));
    EXPECT_EQ(pad.keys, (QList<int>{ Qt::Key_A, Qt::Key_S, -Qt::Key_S, -Qt::Key_A }));
    EXPECT_TRUE(fails(QStringLiteral("input_keys"),
                      with({ { QStringLiteral("keys"), QStringLiteral("A+S") },
                             { QStringLiteral("dryRun"), true } })));
}

/// @brief Notes the mouse events it gets: "press left (10, 20)", "move left (30, 20)".
class MouseLog : public QWidget
{
public:
    QStringList events; ///< In order.

protected:
    /// @brief Notes a press, with its button.
    void mousePressEvent(QMouseEvent *e) override { note(QStringLiteral("press"), e, e->button()); }
    /// @brief Notes a move, with the buttons down.
    void mouseMoveEvent(QMouseEvent *e) override { note(QStringLiteral("move"), e, e->buttons()); }
    /// @brief Notes a release, with its button.
    void mouseReleaseEvent(QMouseEvent *e) override
    {
        note(QStringLiteral("release"), e, e->button());
    }

private:
    /// @brief Notes @p what event @p e was, with @p buttons.
    void note(const QString &what, const QMouseEvent *e, Qt::MouseButtons buttons)
    {
        QString b = QString::number(buttons.toInt());
        if (buttons == Qt::LeftButton) {
            b = QStringLiteral("left");
        } else if (buttons == Qt::NoButton) {
            b = QStringLiteral("none");
        }
        events << QStringLiteral("%1 %2 (%3, %4)")
                          .arg(what, b)
                          .arg(e->position().x())
                          .arg(e->position().y());
    }
};

TEST_F(GuiTest, AMouseButtonHeldDownStaysDownUntilLetGo)
{
    // Design 0185: held across calls, moved with, its own click refused, and let go.
    MouseLog log;
    log.setObjectName(QStringLiteral("mouselog"));
    log.setMouseTracking(true);
    log.resize(200, 120);
    log.show();
    ASSERT_TRUE(QTest::qWaitForWindowExposed(&log, 2000));
    const auto in = [](QJsonObject more) {
        more.insert(QStringLiteral("window"), QStringLiteral("mouselog"));
        return more;
    };

    QString t = text(QStringLiteral("input_click"),
                     in({ { QStringLiteral("x"), 10 },
                          { QStringLiteral("y"), 20 },
                          { QStringLiteral("hold"), true } }));
    EXPECT_TRUE(t.startsWith(QStringLiteral("Held the left button down at (10, 20)")))
            << t.toStdString();
    EXPECT_TRUE(t.contains(QStringLiteral("Buttons still held: left (input_click with release "
                                          "lets go).")))
            << t.toStdString();
    EXPECT_EQ(log.events.last(), QStringLiteral("press left (10, 20)"));
    bool listed = false;
    const QJsonArray windows = call(QStringLiteral("window_list"))
                                       .value(QStringLiteral("structuredContent"))
                                       .toObject()
                                       .value(QStringLiteral("windows"))
                                       .toArray();
    for (const auto &v : windows) {
        if (v.toObject().value(QStringLiteral("objectName")) == QLatin1String("mouselog"))
            listed = v.toObject().value(QStringLiteral("heldButtons")) == QJsonArray{ "left" };
    }
    EXPECT_TRUE(listed);

    // A move carries it, and a click or drag of it is refused while it is held.
    log.events.clear();
    t = text(QStringLiteral("input_move"),
             in({ { QStringLiteral("x"), 30 }, { QStringLiteral("y"), 20 } }));
    EXPECT_TRUE(log.events.contains(QStringLiteral("move left (30, 20)")))
            << log.events.join(QStringLiteral("; ")).toStdString();
    EXPECT_TRUE(t.contains(QStringLiteral("Buttons still held: left"))) << t.toStdString();
    const QJsonObject refused =
            call(QStringLiteral("input_click"),
                 in({ { QStringLiteral("x"), 30 }, { QStringLiteral("y"), 20 } }));
    EXPECT_TRUE(refused.value(QStringLiteral("isError")).toBool());
    EXPECT_TRUE(QJsonDocument(refused).toJson().contains("The left button is held"));
    EXPECT_TRUE(fails(QStringLiteral("input_drag"),
                      in({ { QStringLiteral("x"), 30 },
                           { QStringLiteral("y"), 20 },
                           { QStringLiteral("toX"), 40 },
                           { QStringLiteral("toY"), 20 } })));
    EXPECT_TRUE(
            fails(QStringLiteral("input_click"),
                  in({ { QStringLiteral("hold"), true }, { QStringLiteral("release"), true } })));

    // Let go where the pointer is, then a release with nothing held answers at once.
    log.events.clear();
    t = text(QStringLiteral("input_click"), { { QStringLiteral("release"), true } });
    EXPECT_TRUE(t.startsWith(QStringLiteral("Released the left button at (30, 20)")))
            << t.toStdString();
    EXPECT_FALSE(t.contains(QStringLiteral("Buttons still held"))) << t.toStdString();
    EXPECT_EQ(log.events, QStringList{ QStringLiteral("release left (30, 20)") });
    t = text(QStringLiteral("input_click"), { { QStringLiteral("release"), true } });
    EXPECT_TRUE(t.startsWith(QStringLiteral("Released no button: left isn't held")))
            << t.toStdString();

    // Held, and let go at another point: moved there with it down.
    text(QStringLiteral("input_click"),
         in({ { QStringLiteral("x"), 50 },
              { QStringLiteral("y"), 60 },
              { QStringLiteral("hold"), true } }));
    log.events.clear();
    text(QStringLiteral("input_click"),
         in({ { QStringLiteral("x"), 90 },
              { QStringLiteral("y"), 60 },
              { QStringLiteral("release"), true } }));
    EXPECT_EQ(log.events,
              (QStringList{ QStringLiteral("move left (90, 60)"),
                            QStringLiteral("release left (90, 60)") }));
}

// Design 0185: a held button keeps the window it was pressed in, as a real pointer's grab
// does: a move over another window, and the release, go to it.
TEST_F(GuiTest, AHeldButtonKeepsTheWindowItWasPressedIn)
{
    MouseLog pressedIn;
    MouseLog other;
    pressedIn.setObjectName(QStringLiteral("pressedIn"));
    other.setObjectName(QStringLiteral("other"));
    for (MouseLog *w : { &pressedIn, &other }) {
        w->setMouseTracking(true);
        w->resize(200, 120);
    }
    pressedIn.move(100, 100);
    other.move(400, 100);
    pressedIn.show();
    other.show();
    ASSERT_TRUE(QTest::qWaitForWindowExposed(&pressedIn, 2000));
    ASSERT_TRUE(QTest::qWaitForWindowExposed(&other, 2000));

    text(QStringLiteral("input_click"),
         { { QStringLiteral("window"), QStringLiteral("pressedIn") },
           { QStringLiteral("x"), 10 },
           { QStringLiteral("y"), 20 },
           { QStringLiteral("hold"), true } });
    pressedIn.events.clear();
    text(QStringLiteral("input_move"),
         { { QStringLiteral("window"), QStringLiteral("other") },
           { QStringLiteral("x"), 10 },
           { QStringLiteral("y"), 20 } });
    bool listed = false;
    const QJsonArray windows = call(QStringLiteral("window_list"))
                                       .value(QStringLiteral("structuredContent"))
                                       .toObject()
                                       .value(QStringLiteral("windows"))
                                       .toArray();
    for (const auto &v : windows) {
        if (v.toObject().value(QStringLiteral("objectName")) == QLatin1String("pressedIn"))
            listed = v.toObject().value(QStringLiteral("heldButtons")) == QJsonArray{ "left" };
    }
    EXPECT_TRUE(listed);
    text(QStringLiteral("input_click"), { { QStringLiteral("release"), true } });

    const QPoint at = pressedIn.mapFromGlobal(other.mapToGlobal(QPoint(10, 20)));
    const QString where = QStringLiteral("(%1, %2)").arg(at.x()).arg(at.y());
    EXPECT_EQ(pressedIn.events,
              (QStringList{ QStringLiteral("move left ") + where,
                            QStringLiteral("release left ") + where }));
    EXPECT_FALSE(other.events.join(QLatin1Char(' ')).contains(QStringLiteral("left")))
            << other.events.join(QStringLiteral("; ")).toStdString();

    // Let go, the pointer goes where it is sent again.
    other.events.clear();
    text(QStringLiteral("input_move"),
         { { QStringLiteral("window"), QStringLiteral("other") },
           { QStringLiteral("x"), 30 },
           { QStringLiteral("y"), 20 } });
    EXPECT_TRUE(other.events.contains(QStringLiteral("move none (30, 20)")))
            << other.events.join(QStringLiteral("; ")).toStdString();
}

TEST_F(GuiTest, TypeText)
{
    edit->clear();
    const QString t = text(QStringLiteral("input_text"),
                           { { QStringLiteral("object"), QStringLiteral("edit") },
                             { QStringLiteral("text"), QStringLiteral("Hi there, 42! ü😀") } });
    EXPECT_TRUE(t.startsWith(QStringLiteral("Typed 16 character(s)"))) << t.toStdString();
    EXPECT_EQ(edit->text(), QStringLiteral("Hi there, 42! ü😀"));

    int returns = 0;
    QObject::connect(edit, &QLineEdit::returnPressed, [&] { ++returns; });
    text(QStringLiteral("input_text"), { { QStringLiteral("text"), QStringLiteral("\n\r\t") } });
    EXPECT_EQ(returns, 2);

    EXPECT_TRUE(fails(QStringLiteral("input_text"),
                      { { QStringLiteral("text"), QStringLiteral("x") },
                        { QStringLiteral("object"), QStringLiteral("nobody") } }));
}

TEST_F(GuiTest, InputIntoQuick)
{
    auto *input = quick->findChild<QQuickItem *>(QStringLiteral("input"));
    ASSERT_NE(input, nullptr);
    text(QStringLiteral("input_text"),
         { { QStringLiteral("object"), QStringLiteral("input") },
           { QStringLiteral("text"), QStringLiteral("qml") } });
    EXPECT_EQ(input->property("text").toString(), QStringLiteral("qml"));
    EXPECT_TRUE(input->hasActiveFocus());

    text(QStringLiteral("input_click"), { { QStringLiteral("object"), QStringLiteral("box") } });
    EXPECT_EQ(quick->property("clicks").toInt(), 1);
}

namespace {

/// @brief Deletes the widget it filters, later, when a mouse move reaches it.
class DeleteOnMouseMove : public QObject
{
public:
    /// @brief Filters @p widget's events (and is deleted with it).
    explicit DeleteOnMouseMove(QWidget *widget) : QObject(widget) { }

    /// @brief Schedules the deletion on the first mouse move.
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        if (event->type() == QEvent::MouseMove || event->type() == QEvent::Enter)
            watched->deleteLater();
        return false;
    }
};

} // namespace

TEST_F(GuiTest, WindowClosedWhileSettling)
{
    auto *popup = new QWidget;
    popup->setObjectName(QStringLiteral("doomed"));
    popup->setWindowTitle(QStringLiteral("Doomed"));
    popup->resize(80, 80);
    popup->show();
    ASSERT_TRUE(QTest::qWaitForWindowExposed(popup));
    // Close it when the move arrives, so it goes while the tool waits for the application to
    // settle. (A fixed delay raced the tool finding the window, on a slow machine.)
    popup->setMouseTracking(true); // a plain move reaches it
    popup->installEventFilter(new DeleteOnMouseMove(popup));
    const QString t = text(QStringLiteral("input_move"),
                           { { QStringLiteral("window"), QStringLiteral("Doomed") },
                             { QStringLiteral("x"), 5 },
                             { QStringLiteral("y"), 5 },
                             { QStringLiteral("settleMs"), 200 } });
    EXPECT_TRUE(t.contains(QStringLiteral("window closed"))) << t.toStdString();
}

TEST_F(GuiTest, ClickAWidgetInAGraphicsScene)
{
    // A widget embedded with a QGraphicsProxyWidget is shown in the scene's view, not in a
    // window of its own. This one was shown on its own first, so it has a window, which is
    // hidden once it is embedded; the click must go to the view's window instead.
    auto *panel = new QWidget;
    panel->resize(160, 80);
    auto *proxied = new QPushButton(QStringLiteral("Proxied"), panel);
    proxied->setObjectName(QStringLiteral("proxiedButton"));
    proxied->setGeometry(20, 20, 100, 30);
    int clicks = 0;
    QObject::connect(proxied, &QPushButton::clicked, [&clicks] { ++clicks; });
    panel->show();
    ASSERT_TRUE(QTest::qWaitForWindowExposed(panel));
    panel->hide();
    ASSERT_NE(panel->windowHandle(), nullptr);

    QGraphicsScene scene;
    QGraphicsProxyWidget *proxy = scene.addWidget(panel); // takes the panel
    proxy->setPos(40, 30);
    panel->show(); // in the scene, now
    QGraphicsView view(&scene);
    view.setWindowTitle(QStringLiteral("Scene Window"));
    view.setSceneRect(0, 0, 400, 300);
    view.scale(1.5, 1.5);
    view.resize(700, 500);
    view.show();
    ASSERT_TRUE(QTest::qWaitForWindowExposed(&view));

    const QString t = text(QStringLiteral("input_click"),
                           { { QStringLiteral("object"), QStringLiteral("proxiedButton") },
                             { QStringLiteral("settleMs"), 0 } });
    EXPECT_EQ(clicks, 1) << t.toStdString();
    EXPECT_TRUE(t.startsWith(QStringLiteral("Clicked at"))) << t.toStdString();
    // The scene hands it from the view to the widget: Qt's doing, not the application's.
    EXPECT_TRUE(t.contains(QStringLiteral("proxiedButton"))) << t.toStdString();
    EXPECT_FALSE(t.contains(QStringLiteral("sent on"))) << t.toStdString();

    // A screenshot of it is cropped from the view's window, scaled with the view.
    const QPoint origin =
            view.viewport()->mapTo(&view, view.mapFromScene(proxy->mapToScene(QPointF(20, 20))));
    const QString shot =
            resultText(call(QStringLiteral("window_screenshot"),
                            { { QStringLiteral("object"), QStringLiteral("proxiedButton") } }));
    EXPECT_TRUE(shot.contains(QStringLiteral(", 150x45 px."))) << shot.toStdString();
    EXPECT_TRUE(shot.contains(
            QStringLiteral("(%1 + px / 1, %2 + py / 1)").arg(origin.x()).arg(origin.y())))
            << shot.toStdString();
}

TEST_F(GuiTest, InputToAnInactiveWindowSaysSo)
{
    // Another window takes activation; input to the form still arrives, and the structured
    // content says the form wasn't active (designs 0047, 0099).
    QWidget other;
    other.setWindowTitle(QStringLiteral("Other Window"));
    other.resize(120, 80);
    other.show();
    other.activateWindow();
    ASSERT_TRUE(QTest::qWaitForWindowActive(&other, 2000));
    ASSERT_FALSE(form->isActiveWindow());

    // A pointer tool: no note, since pointer events arrive as usual, but the structured
    // field says it (design 0099).
    QJsonObject r = call(QStringLiteral("input_click"),
                         { { QStringLiteral("object"), QStringLiteral("button") },
                           { QStringLiteral("settleMs"), 0 } });
    EXPECT_EQ(buttonClicks, 1);
    QString t = resultText(r);
    EXPECT_FALSE(t.contains(QStringLiteral("wasn't active"))) << t.toStdString();
    EXPECT_EQ(r.value(QStringLiteral("structuredContent"))
                      .toObject()
                      .value(QStringLiteral("windowActive")),
              QJsonValue(false));

    // Active again: no note, and no windowActive field (the structured content has only
    // what changed, design 0130).
    form->activateWindow();
    ASSERT_TRUE(QTest::qWaitForWindowActive(form.get(), 2000));
    r = call(QStringLiteral("input_move"),
             { { QStringLiteral("object"), QStringLiteral("button") },
               { QStringLiteral("settleMs"), 0 } });
    t = resultText(r);
    EXPECT_FALSE(t.contains(QStringLiteral("wasn't active"))) << t.toStdString();
    const QJsonObject structured = r.value(QStringLiteral("structuredContent")).toObject();
    EXPECT_EQ(QStringList(structured.keys()),
              QStringList({ QStringLiteral("$message"), QStringLiteral("changes") }));
}

/// @brief Puts the application in the background: another window takes activation, then
///        goes, so no window of the application is active (design 0078).
void putInBackground()
{
    auto *other = new QWidget;
    other->resize(120, 80);
    other->show();
    other->activateWindow();
    ASSERT_TRUE(QTest::qWaitForWindowActive(other, 2000));
    delete other;
    ASSERT_EQ(QGuiApplication::focusWindow(), nullptr);
}

/// @brief Sets an environment variable for a test's scope.
class ScopedEnv
{
public:
    /// @brief Sets @p name to @p value until the end of the scope.
    ScopedEnv(const char *name, const QByteArray &value) : m_name(name) { qputenv(m_name, value); }
    /// @brief Unsets it.
    ~ScopedEnv() { qunsetenv(m_name); }
    ScopedEnv(const ScopedEnv &) = delete;
    ScopedEnv &operator=(const ScopedEnv &) = delete;
    ScopedEnv(ScopedEnv &&) = delete;
    ScopedEnv &operator=(ScopedEnv &&) = delete;

private:
    const char *m_name; ///< The variable.
};

TEST_F(GuiTest, KeysFromTheBackgroundActInsideQtOnly)
{
    ASSERT_EQ(call(QStringLiteral("app_info"))
                      .value(QStringLiteral("structuredContent"))
                      .toObject()
                      .value(QStringLiteral("activateInsideQt"))
                      .toString(),
              QStringLiteral("on"));
    auto *save = new QAction(QStringLiteral("Save"), form.get());
    save->setObjectName(QStringLiteral("saveAction"));
    save->setShortcut(QKeySequence(QStringLiteral("Ctrl+J")));
    form->addAction(save);
    int saves = 0;
    QObject::connect(save, &QAction::triggered, [&] { ++saves; });
    int focusChanges = 0;
    QObject::connect(qGuiApp, &QGuiApplication::focusWindowChanged, form.get(),
                     [&] { ++focusChanges; });
    putInBackground();
    focusChanges = 0;

    // The shortcut fires, as in an active window, and the window is inactive again after
    // the call (design 0079).
    const QJsonObject r = call(QStringLiteral("input_keys"),
                               { { QStringLiteral("object"), QStringLiteral("edit") },
                                 { QStringLiteral("keys"), QStringLiteral("Ctrl+J") },
                                 { QStringLiteral("settleMs"), 0 } });
    QString t = resultText(r);
    EXPECT_EQ(saves, 1) << t.toStdString();
    EXPECT_EQ(QGuiApplication::focusWindow(), nullptr);
    EXPECT_EQ(focusChanges, 2);
    EXPECT_TRUE(t.contains(QStringLiteral("Note: the application is in the background, so "
                                          "Sonde made")))
            << t.toStdString();
    EXPECT_TRUE(t.contains(QStringLiteral("Focus: unchanged, ") + ObjectTree::idFor(edit)))
            << t.toStdString();
    const QJsonObject structured = r.value(QStringLiteral("structuredContent")).toObject();
    EXPECT_EQ(structured.value(QStringLiteral("activatedInQt")), QJsonValue(true));
    EXPECT_EQ(structured.value(QStringLiteral("windowActive")), QJsonValue(false));

    // Typed text reaches the focus widget; the note is short now.
    edit->clear();
    t = text(QStringLiteral("input_text"),
             { { QStringLiteral("text"), QStringLiteral("Kiwi") },
               { QStringLiteral("settleMs"), 0 } });
    EXPECT_EQ(edit->text(), QStringLiteral("Kiwi"));
    EXPECT_TRUE(t.contains(QStringLiteral("\n(Active inside Qt for this call.)")))
            << t.toStdString();
    EXPECT_FALSE(t.contains(QStringLiteral("Note:"))) << t.toStdString();
    EXPECT_EQ(QGuiApplication::focusWindow(), nullptr);
    // What changed is the text, not the window's activation, which Sonde lent the call and
    // took back (tour run 15).
    EXPECT_TRUE(t.contains(QStringLiteral("Kiwi"))) << t.toStdString();
    EXPECT_FALSE(t.contains(QStringLiteral("isActiveWindow"))) << t.toStdString();

    // The mouse tools leave the window as it is, and say so only in the structured content
    // (design 0099).
    const QJsonObject moved = call(QStringLiteral("input_move"),
                                   { { QStringLiteral("object"), QStringLiteral("button") },
                                     { QStringLiteral("settleMs"), 0 } });
    t = resultText(moved);
    EXPECT_FALSE(t.contains(QStringLiteral("wasn't active"))) << t.toStdString();
    EXPECT_EQ(moved.value(QStringLiteral("structuredContent"))
                      .toObject()
                      .value(QStringLiteral("windowActive")),
              QJsonValue(false));
}

// Design 0143: with a dialog of the form active, the form says it is active, but its
// shortcuts don't match; input_keys activates it first, and says where the focus was.
TEST_F(GuiTest, KeysActivateAWindowWhoseDialogHasTheFocus)
{
    auto *save = new QAction(QStringLiteral("Save"), form.get());
    save->setShortcut(QKeySequence(QStringLiteral("Ctrl+J")));
    form->addAction(save);
    int saves = 0;
    QObject::connect(save, &QAction::triggered, [&] { ++saves; });
    auto *dialog = new QDialog(form.get());
    dialog->setWindowTitle(QStringLiteral("Find"));
    dialog->resize(100, 60);
    dialog->show();
    dialog->activateWindow();
    // Not qWaitForWindowActive(): a transient window is active as soon as its parent is.
    ASSERT_TRUE(QTest::qWaitFor(
            [&] { return QGuiApplication::focusWindow() == dialog->windowHandle(); }, 2000));
    ASSERT_TRUE(form->windowHandle()->isActive());

    const QString t = text(QStringLiteral("input_keys"),
                           { { QStringLiteral("object"), QStringLiteral("edit") },
                             { QStringLiteral("keys"), QStringLiteral("Ctrl+J") },
                             { QStringLiteral("settleMs"), 0 } });
    EXPECT_EQ(saves, 1) << t.toStdString();
    EXPECT_EQ(QGuiApplication::focusWindow(), form->windowHandle());
    EXPECT_TRUE(t.contains(QStringLiteral("\nActivated ") + ObjectTree::idFor(form.get())
                           + QStringLiteral(" QWidget \"Form Window\": the focus was in its ")
                           + ObjectTree::idFor(dialog)))
            << t.toStdString();
    delete dialog;
}

// Design 0143: an open menu keeps the focus; keys go to it, and it stays open.
TEST_F(GuiTest, KeysLeaveAnOpenMenuOpen)
{
    QMenu menu(form.get());
    menu.addAction(QStringLiteral("One"));
    menu.addAction(QStringLiteral("Two"));
    menu.popup(form->mapToGlobal(QPoint(10, 10)));
    ASSERT_TRUE(QTest::qWaitForWindowExposed(&menu));
    if (QGuiApplication::focusWindow() != menu.windowHandle())
        GTEST_SKIP() << "this platform doesn't give an open menu the focus";

    const QString t = text(QStringLiteral("input_keys"),
                           { { QStringLiteral("window"), QStringLiteral("Form Window") },
                             { QStringLiteral("keys"), QStringLiteral("Down") },
                             { QStringLiteral("settleMs"), 0 } });
    EXPECT_TRUE(menu.isVisible()) << t.toStdString();
    EXPECT_FALSE(t.contains(QStringLiteral("Activated "))) << t.toStdString();
}

TEST_F(GuiTest, KeysFromTheBackgroundReachAQuickItemWithActiveFocus)
{
    // A Qt Quick item gets active focus only in an active window: inside Qt is enough
    // (design 0079), for a Shortcut and for typed text.
    QQmlComponent component(&engine);
    component.setData("import QtQuick\n"
                      "Shortcut { sequence: 'Ctrl+J'; property int fired: 0; "
                      "onActivated: fired++ }",
                      QUrl());
    const std::unique_ptr<QObject> shortcut(component.create());
    ASSERT_TRUE(shortcut) << component.errorString().toStdString();
    shortcut->setParent(quick->contentItem());
    putInBackground();

    QString t = text(QStringLiteral("input_text"),
                     { { QStringLiteral("object"), QStringLiteral("input") },
                       { QStringLiteral("text"), QStringLiteral("Fig") },
                       { QStringLiteral("settleMs"), 0 } });
    auto *input = quick->findChild<QQuickItem *>(QStringLiteral("input"));
    ASSERT_TRUE(input);
    EXPECT_EQ(input->property("text").toString(), QStringLiteral("Fig")) << t.toStdString();
    t = text(QStringLiteral("input_keys"),
             { { QStringLiteral("window"), QStringLiteral("Quick Window") },
               { QStringLiteral("keys"), QStringLiteral("Ctrl+J") },
               { QStringLiteral("settleMs"), 0 } });
    EXPECT_EQ(shortcut->property("fired").toInt(), 1) << t.toStdString();
    EXPECT_EQ(QGuiApplication::focusWindow(), nullptr);
}

// The review of 1.15.0: calls without a session (2026-07-28 over HTTP) can't be told apart,
// so each gets the full inactive-window note, not the short line meant for a session told it.
TEST_F(GuiTest, EveryCallWithoutASessionGetsTheFullInactiveNote)
{
    const ScopedEnv off("SONDE_ACTIVATE_INSIDE_QT", "0");
    ASSERT_TRUE(server.listenHttp(QHostAddress::LocalHost, 0));
    putInBackground();
    const auto keys = [this] {
        const QJsonObject params{
            { QStringLiteral("name"), QStringLiteral("input_keys") },
            { QStringLiteral("arguments"),
              QJsonObject{ { QStringLiteral("object"), QStringLiteral("edit") },
                           { QStringLiteral("keys"), QStringLiteral("A") },
                           { QStringLiteral("settleMs"), 0 } } },
            { QStringLiteral("_meta"),
              QJsonObject{ { QStringLiteral("io.modelcontextprotocol/protocolVersion"),
                             QStringLiteral("2026-07-28") },
                           { QStringLiteral("io.modelcontextprotocol/clientCapabilities"),
                             QJsonObject() } } }
        };
        const QByteArray body =
                QJsonDocument(
                        QJsonObject{ { QStringLiteral("jsonrpc"), QStringLiteral("2.0") },
                                     { QStringLiteral("id"), 1 },
                                     { QStringLiteral("method"), QStringLiteral("tools/call") },
                                     { QStringLiteral("params"), params } })
                        .toJson(QJsonDocument::Compact);
        const HttpResponse r = http(server.httpPort(), "POST", "/mcp",
                                    { { "Content-Type", "application/json" },
                                      { "Accept", "application/json, text/event-stream" },
                                      { "MCP-Protocol-Version", "2026-07-28" },
                                      { "Mcp-Method", "tools/call" },
                                      { "Mcp-Name", "input_keys" } },
                                    body);
        return resultText(r.json().value(QStringLiteral("result")).toObject());
    };
    for (int i = 0; i < 2; ++i) {
        const QString t = keys();
        EXPECT_TRUE(t.contains(QStringLiteral("Note:"))) << i << ": " << t.toStdString();
        EXPECT_FALSE(t.contains(QStringLiteral("(Window inactive.)"))) << t.toStdString();
    }
}

TEST_F(GuiTest, KeysFromTheBackgroundWithoutActivationInsideQtSayWhatTheyMissed)
{
    // Turned off, Sonde acts on the inactive window as design 0078 says.
    const ScopedEnv off("SONDE_ACTIVATE_INSIDE_QT", "0");
    ASSERT_EQ(call(QStringLiteral("app_info"))
                      .value(QStringLiteral("structuredContent"))
                      .toObject()
                      .value(QStringLiteral("activateInsideQt"))
                      .toString(),
              QStringLiteral("off"));
    auto *save = new QAction(QStringLiteral("Save"), form.get());
    save->setObjectName(QStringLiteral("saveAction"));
    save->setShortcut(QKeySequence(QStringLiteral("Ctrl+J")));
    form->addAction(save);
    int saves = 0;
    QObject::connect(save, &QAction::triggered, [&] { ++saves; });
    putInBackground();

    // A shortcut: not activated, not fired, and the reply says so in full (design 0078).
    const QJsonObject r = call(QStringLiteral("input_keys"),
                               { { QStringLiteral("object"), QStringLiteral("edit") },
                                 { QStringLiteral("keys"), QStringLiteral("Ctrl+J") },
                                 { QStringLiteral("settleMs"), 0 } });
    QString t = resultText(r);
    EXPECT_EQ(saves, 0);
    EXPECT_FALSE(form->isActiveWindow()) << "activated across applications";
    EXPECT_TRUE(t.contains(QStringLiteral("wasn't active (the application is in the background). "
                                          "Ctrl+J is the shortcut of")))
            << t.toStdString();
    EXPECT_TRUE(t.contains(QStringLiteral("QAction#saveAction, but it didn't fire: shortcuts need "
                                          "an active window. Keyboard focus")))
            << t.toStdString();
    EXPECT_TRUE(t.contains(QStringLiteral("Focus: unchanged; none while the window is inactive; "
                                          "its keys go to")))
            << t.toStdString();
    const QJsonObject missed = r.value(QStringLiteral("structuredContent"))
                                       .toObject()
                                       .value(QStringLiteral("missedShortcut"))
                                       .toObject();
    EXPECT_EQ(missed.value(QStringLiteral("keys")).toString(), QStringLiteral("Ctrl+J"));
    EXPECT_TRUE(missed.value(QStringLiteral("action"))
                        .toString()
                        .contains(QStringLiteral("saveAction")));

    // A plain key: the short line, and the key still reaches the field.
    edit->clear();
    t = text(
            QStringLiteral("input_keys"),
            { { QStringLiteral("keys"), QStringLiteral("A") }, { QStringLiteral("settleMs"), 0 } });
    EXPECT_TRUE(t.contains(QStringLiteral("\n(Window inactive.)"))) << t.toStdString();
    EXPECT_FALSE(t.contains(QStringLiteral("Note:"))) << t.toStdString();
    EXPECT_EQ(edit->text(), QStringLiteral("a"));

    // A missed shortcut brings the full note back.
    t = text(QStringLiteral("input_keys"),
             { { QStringLiteral("keys"), QStringLiteral("Ctrl+J") },
               { QStringLiteral("settleMs"), 0 } });
    EXPECT_TRUE(t.contains(QStringLiteral("Note:"))) << t.toStdString();

    // Active again, then in the background again: the full note once more.
    form->activateWindow();
    ASSERT_TRUE(QTest::qWaitForWindowActive(form.get(), 2000));
    t = text(QStringLiteral("input_keys"),
             { { QStringLiteral("keys"), QStringLiteral("Ctrl+J") },
               { QStringLiteral("settleMs"), 0 } });
    EXPECT_EQ(saves, 1) << t.toStdString();
    EXPECT_FALSE(t.contains(QStringLiteral("wasn't active"))) << t.toStdString();
    putInBackground();
    t = text(QStringLiteral("input_keys"),
             { { QStringLiteral("keys"), QStringLiteral("Ctrl+J") },
               { QStringLiteral("settleMs"), 0 } });
    EXPECT_TRUE(t.contains(QStringLiteral("Note:"))) << t.toStdString();
}

TEST_F(GuiTest, KeysStillActivateAnotherOfTheApplicationsWindows)
{
    QWidget other;
    other.resize(120, 80);
    other.show();
    other.activateWindow();
    ASSERT_TRUE(QTest::qWaitForWindowActive(&other, 2000));

    const QString t = text(QStringLiteral("input_keys"),
                           { { QStringLiteral("object"), QStringLiteral("edit") },
                             { QStringLiteral("keys"), QStringLiteral("A") },
                             { QStringLiteral("settleMs"), 0 } });
    EXPECT_TRUE(form->isActiveWindow()) << t.toStdString();
    EXPECT_FALSE(t.contains(QStringLiteral("wasn't active"))) << t.toStdString();
}

TEST_F(GuiTest, ClickReportsDelivery)
{
    const QString t = text(QStringLiteral("input_click"),
                           { { QStringLiteral("object"), QStringLiteral("button") },
                             { QStringLiteral("settleMs"), 0 } });
    EXPECT_TRUE(t.contains(QStringLiteral("Delivered to"))) << t.toStdString();
    // A release that goes where the press did shares its line (design 0099).
    EXPECT_TRUE(t.contains(QStringLiteral("press, release: ") + ObjectTree::idFor(button)))
            << t.toStdString();
    EXPECT_FALSE(t.contains(QStringLiteral("did not reach"))) << t.toStdString();
}

namespace {
/// @brief Acts on the release, as QTabBar does on a middle click: ignores the press.
class ActsOnRelease : public QWidget
{
public:
    using QWidget::QWidget;
    int releases = 0; ///< Releases it took.

protected:
    /// @brief Ignores the press, which goes on to the parent.
    void mousePressEvent(QMouseEvent *event) override { event->ignore(); }
    /// @brief Takes the release.
    void mouseReleaseEvent(QMouseEvent *event) override
    {
        ++releases;
        event->accept();
    }
};

/// @brief Sends a wheel event on to @p target from its own handler, as Dolphin's smooth
///        scroller does.
class SendsWheelOn : public QWidget
{
public:
    /// @brief Sends its wheel events on to @p target.
    SendsWheelOn(QWidget *target, QWidget *parent) : QWidget(parent), m_target(target) { }

protected:
    /// @brief Sends a copy of @p event to the target, and takes it.
    void wheelEvent(QWheelEvent *event) override
    {
        QWheelEvent copy(event->position(), event->globalPosition(), event->pixelDelta(),
                         event->angleDelta(), event->buttons(), event->modifiers(), event->phase(),
                         event->inverted());
        QCoreApplication::sendEvent(m_target, &copy);
        event->accept();
    }

private:
    QWidget *m_target; ///< Where its wheel events go.
};
} // namespace

TEST_F(GuiTest, ClickReportsAReleaseThatWentElsewhere)
{
    // The press goes up to the form, the release stays: the reply shows both (design 0099).
    auto *widget = new ActsOnRelease(form.get());
    widget->setObjectName(QStringLiteral("onRelease"));
    widget->setGeometry(button->geometry());
    widget->show();
    widget->raise();
    const QString t = text(QStringLiteral("input_click"),
                           { { QStringLiteral("object"), QStringLiteral("onRelease") },
                             { QStringLiteral("settleMs"), 0 } });
    const QString id = ObjectTree::idFor(widget);
    EXPECT_EQ(widget->releases, 1);
    delete widget;
    EXPECT_TRUE(t.contains(QStringLiteral("  press: ") + id)) << t.toStdString();
    EXPECT_TRUE(t.contains(QStringLiteral("  release: ") + id)) << t.toStdString();
}

TEST_F(GuiTest, ScrollReportsAnEventSentOnByAHandler)
{
    // The sibling it is sent to isn't the sender's parent: Qt didn't pass it up.
    auto *sink = new QWidget(form.get());
    sink->setObjectName(QStringLiteral("sink"));
    auto *sender = new SendsWheelOn(sink, form.get());
    sender->setObjectName(QStringLiteral("sender"));
    sender->setGeometry(button->geometry());
    sender->show();
    sender->raise();
    const QString t = text(QStringLiteral("input_scroll"),
                           { { QStringLiteral("object"), QStringLiteral("sender") },
                             { QStringLiteral("deltaY"), 1 },
                             { QStringLiteral("settleMs"), 0 } });
    const QString senderId = ObjectTree::describeBrief(sender);
    const QString sinkId = ObjectTree::describeBrief(sink);
    delete sender;
    delete sink;
    EXPECT_TRUE(t.contains(senderId + QStringLiteral(" -> (sent on, not passed up) ") + sinkId))
            << t.toStdString();
}

TEST_F(GuiTest, ClickThroughAnOverlayIsExplained)
{
    // A plain QWidget over the button: it ignores the press, which goes to the
    // form instead. The button never sees it.
    auto *overlay = new QWidget(form.get());
    overlay->setObjectName(QStringLiteral("overlay"));
    overlay->setGeometry(button->geometry());
    overlay->show();
    overlay->raise();
    const QString t = text(QStringLiteral("input_click"),
                           { { QStringLiteral("object"), QStringLiteral("button") },
                             { QStringLiteral("settleMs"), 0 } });
    EXPECT_EQ(buttonClicks, 0);
    const QString chain = ObjectTree::idFor(overlay) + QStringLiteral(" QWidget#overlay -> ")
            + ObjectTree::idFor(form.get());
    EXPECT_TRUE(t.contains(chain)) << t.toStdString();
    EXPECT_TRUE(t.contains(QStringLiteral("Note: the press did not reach"))) << t.toStdString();
}

TEST_F(GuiTest, APointOutsideWithAnObjectSaysWhatItCountsFrom)
{
    // A point of the window, given with an object: the error said only that points are the
    // window's, and named one the caller hadn't given.
    const QJsonObject r = call(QStringLiteral("input_move"),
                               { { QStringLiteral("object"), QStringLiteral("box") },
                                 { QStringLiteral("x"), 5000 },
                                 { QStringLiteral("y"), 3 } });
    EXPECT_TRUE(r.value(QStringLiteral("isError")).toBool());
    EXPECT_TRUE(resultText(r).startsWith(QStringLiteral("Point (5000, 3) of ")))
            << resultText(r).toStdString();
    EXPECT_TRUE(resultText(r).contains(QStringLiteral("count from its top-left corner")))
            << resultText(r).toStdString();
}

TEST_F(GuiTest, DoubleClickAndDragReportDelivery)
{
    QJsonObject args = centerOf(edit);
    args.insert(QStringLiteral("count"), 2);
    const QString dbl = text(QStringLiteral("input_click"), args);
    EXPECT_TRUE(dbl.contains(QStringLiteral("(double-click) ") + ObjectTree::idFor(edit)))
            << dbl.toStdString();

    const QString drag = text(QStringLiteral("input_drag"),
                              { { QStringLiteral("object"), QStringLiteral("slider") },
                                { QStringLiteral("toX"), 5 },
                                { QStringLiteral("toY"), 5 } });
    EXPECT_TRUE(drag.contains(QStringLiteral("press: ") + ObjectTree::idFor(slider)))
            << drag.toStdString();
}

TEST_F(GuiTest, ScrollAndKeysReportDelivery)
{
    const QString wheel = text(QStringLiteral("input_scroll"),
                               { { QStringLiteral("object"), QStringLiteral("list") },
                                 { QStringLiteral("deltaY"), 1 } });
    EXPECT_TRUE(wheel.contains(QStringLiteral("wheel: "))) << wheel.toStdString();
    EXPECT_FALSE(wheel.contains(QStringLiteral("did not reach"))) << wheel.toStdString();

    const QString typed = text(QStringLiteral("input_text"),
                               { { QStringLiteral("object"), QStringLiteral("edit") },
                                 { QStringLiteral("text"), QStringLiteral("abc") } });
    EXPECT_TRUE(typed.contains(QStringLiteral("key x3: ") + ObjectTree::idFor(edit)))
            << typed.toStdString();

    const QString shortcut = text(QStringLiteral("input_keys"),
                                  { { QStringLiteral("keys"), QStringLiteral("Ctrl+K") } });
    EXPECT_EQ(shortcutHits, 1);
    EXPECT_TRUE(shortcut.contains(QStringLiteral("(shortcut) "))) << shortcut.toStdString();
    EXPECT_TRUE(shortcut.contains(QStringLiteral("QShortcut"))) << shortcut.toStdString();
    EXPECT_FALSE(shortcut.contains(QStringLiteral("key: ") + ObjectTree::idFor(edit)))
            << shortcut.toStdString(); // the Ctrl press
}

TEST_F(GuiTest, MissedTargetNoteNamesTheEvent)
{
    auto *overlay = new QWidget(form.get());
    overlay->setGeometry(list->geometry());
    overlay->show();
    overlay->raise();
    const QString t = text(QStringLiteral("input_scroll"),
                           { { QStringLiteral("object"), QStringLiteral("list") },
                             { QStringLiteral("deltaY"), 1 } });
    EXPECT_TRUE(t.contains(QStringLiteral("Note: the wheel event did not reach")))
            << t.toStdString();
}

// Design 0092: a click whose handler opens a modal dialog with exec() is answered while the
// dialog is open, naming it, and the agent can answer the dialog with the input tools.
TEST_F(GuiTest, AClickThatOpensAModalDialogIsAnsweredWhileItIsOpen)
{
    QPointer<QDialog> open;
    bool accepted = false;
    const QMetaObject::Connection opens = QObject::connect(button, &QPushButton::clicked, [&] {
        QDialog dialog(form.get());
        dialog.setObjectName(QStringLiteral("confirmDialog"));
        dialog.setWindowTitle(QStringLiteral("Save changes?"));
        auto *ok = new QPushButton(QStringLiteral("OK"), &dialog);
        ok->setObjectName(QStringLiteral("okButton"));
        QObject::connect(ok, &QPushButton::clicked, &dialog, &QDialog::accept);
        open = &dialog;
        accepted = dialog.exec() == QDialog::Accepted;
    });
    const int id = client->sendRequest(
            QStringLiteral("tools/call"),
            { { QStringLiteral("name"), QStringLiteral("input_click") },
              { QStringLiteral("arguments"),
                QJsonObject{ { QStringLiteral("object"), QStringLiteral("button") } } } });
    // Runs in the dialog's event loop: the click's answer is there before the dialog closes.
    QJsonObject first;
    QJsonObject second;
    QTimer step;
    QElapsedTimer since;
    since.start();
    bool gaveUp = false;
    QObject::connect(&step, &QTimer::timeout, [&] {
        if (open && first.isEmpty() && since.hasExpired(3000)) {
            gaveUp = true; // never answered while open: close it, so the test fails, not hangs
            open->reject();
            return;
        }
        if (!open || !client->hasResponse(id) || !first.isEmpty())
            return;
        first = client->waitForResponse(id).value(QStringLiteral("result")).toObject();
        second = call(QStringLiteral("input_click"),
                      { { QStringLiteral("object"), QStringLiteral("okButton") } });
    });
    step.start(5);
    ASSERT_TRUE(waitUntil([&] { return accepted || gaveUp; }, 5000));
    step.stop();
    QObject::disconnect(opens);
    ASSERT_FALSE(gaveUp) << "the click wasn't answered while the dialog was open";

    const QString text = resultText(first);
    EXPECT_TRUE(text.startsWith(QStringLiteral("Clicked at"))) << text.toStdString();
    EXPECT_TRUE(text.contains(QStringLiteral("A modal window opened"))) << text.toStdString();
    EXPECT_TRUE(text.contains(QStringLiteral("Save changes?"))) << text.toStdString();
    EXPECT_EQ(first.value(QStringLiteral("structuredContent"))
                      .toObject()
                      .value(QStringLiteral("waiting"))
                      .toObject()
                      .value(QStringLiteral("title"))
                      .toString(),
              QStringLiteral("Save changes?"));
    // The id window_list and the text give it: the QDialog, not its QWindow.
    const QString waitingId = first.value(QStringLiteral("structuredContent"))
                                      .toObject()
                                      .value(QStringLiteral("waiting"))
                                      .toObject()
                                      .value(QStringLiteral("window"))
                                      .toString();
    EXPECT_TRUE(text.contains(waitingId + QStringLiteral(" QDialog"))) << text.toStdString();
    EXPECT_FALSE(second.value(QStringLiteral("isError")).toBool())
            << resultText(second).toStdString();
    // Only one answer reached the client for the first call: replies come in order, so a
    // second one would be here before the ping's.
    ASSERT_FALSE(client->request(QStringLiteral("ping")).isEmpty());
    EXPECT_FALSE(client->hasResponse(id));
}

namespace {

/// @brief A widget that starts a drag, as an item view does: QDrag::exec() from a move with
///        the button down, once the pointer has gone the drag distance.
class DragSource : public QWidget
{
public:
    using QWidget::QWidget;
    int started = 0; ///< Drags started.
    int busyMs = 0; ///< How long it takes to start one.

protected:
    /// @brief Remembers where the drag may start.
    void mousePressEvent(QMouseEvent *e) override { m_pressedAt = e->position(); }
    /// @brief Starts the drag, in a loop of its own, past the drag distance.
    void mouseMoveEvent(QMouseEvent *e) override
    {
        if (!(e->buttons() & Qt::LeftButton)
            || (e->position() - m_pressedAt).manhattanLength()
                    < QApplication::startDragDistance()) {
            return;
        }
        ++started;
        auto *drag = new QDrag(this);
        auto *mime = new QMimeData;
        mime->setText(QStringLiteral("dragged"));
        drag->setMimeData(mime);
        if (busyMs > 0) // qSleep(0) is an error in a debug Qt
            QTest::qSleep(busyMs);
        drag->exec(Qt::CopyAction);
    }

private:
    QPointF m_pressedAt; ///< Where the button went down.
};

/// @brief A widget that takes a drop of text.
class DropTarget : public QWidget
{
public:
    /// @brief A target in @p parent.
    explicit DropTarget(QWidget *parent) : QWidget(parent) { setAcceptDrops(true); }
    QString dropped; ///< The text dropped on it.

protected:
    /// @brief Takes any drag.
    void dragEnterEvent(QDragEnterEvent *e) override { e->acceptProposedAction(); }
    /// @brief Takes any drag, wherever it moves.
    void dragMoveEvent(QDragMoveEvent *e) override { e->acceptProposedAction(); }
    /// @brief Keeps the dropped text.
    void dropEvent(QDropEvent *e) override
    {
        dropped = e->mimeData()->text();
        e->acceptProposedAction();
    }
};

} // namespace

// The settle time counts from the last step: a drag slow to start isn't one that hangs.
TEST_F(GuiTest, ADragSlowToStartIsStillADrag)
{
    if (QGuiApplication::platformName() == QLatin1StringView("offscreen"))
        GTEST_SKIP() << "offscreen's drag ends at once; ctest runs this on minimal too";
    QWidget window;
    window.resize(400, 200);
    auto *source = new DragSource(&window);
    source->setObjectName(QStringLiteral("dragSource"));
    source->setGeometry(10, 10, 150, 150);
    source->busyMs = 300;
    auto *target = new DropTarget(&window);
    target->setObjectName(QStringLiteral("dropTarget"));
    target->setGeometry(230, 10, 150, 150);
    window.show();
    ASSERT_TRUE(QTest::qWaitForWindowExposed(&window));
    QTimer giveUp;
    giveUp.setSingleShot(true);
    QObject::connect(&giveUp, &QTimer::timeout, [] { QDrag::cancel(); });
    giveUp.start(5000);
    const QJsonObject r = call(QStringLiteral("input_drag"),
                               { { QStringLiteral("object"), QStringLiteral("dragSource") },
                                 { QStringLiteral("toObject"), QStringLiteral("dropTarget") } });
    giveUp.stop();
    EXPECT_EQ(target->dropped, QStringLiteral("dragged"));
    EXPECT_TRUE(resultText(r).startsWith(QStringLiteral("Dragged"))) << resultText(r).toStdString();
    EXPECT_FALSE(resultText(r).contains(QStringLiteral("nested event loop")))
            << resultText(r).toStdString();
}

// The review of 1.15.0: a drag the application starts runs QDrag::exec(), whose loop waits
// for the release; input_drag's moves and release must reach it from inside that loop.
TEST_F(GuiTest, ADragTheApplicationStartsIsDropped)
{
    if (QGuiApplication::platformName() == QLatin1StringView("offscreen"))
        GTEST_SKIP() << "offscreen's drag ends at once; ctest runs this on minimal too";
    QWidget window;
    window.setWindowTitle(QStringLiteral("Drag Window"));
    window.resize(400, 200);
    auto *source = new DragSource(&window);
    source->setObjectName(QStringLiteral("dragSource"));
    source->setGeometry(10, 10, 150, 150);
    auto *target = new DropTarget(&window);
    target->setObjectName(QStringLiteral("dropTarget"));
    target->setGeometry(230, 10, 150, 150);
    window.show();
    ASSERT_TRUE(QTest::qWaitForWindowExposed(&window));

    // Never left hanging: a drag still open after 5 s is cancelled, and the test fails.
    QTimer giveUp;
    giveUp.setSingleShot(true);
    QObject::connect(&giveUp, &QTimer::timeout, [] { QDrag::cancel(); });
    giveUp.start(5000);
    const QJsonObject r = call(QStringLiteral("input_drag"),
                               { { QStringLiteral("object"), QStringLiteral("dragSource") },
                                 { QStringLiteral("toObject"), QStringLiteral("dropTarget") } });
    EXPECT_TRUE(waitUntil([&] { return !target->dropped.isEmpty(); }, 3000));
    giveUp.stop();
    EXPECT_EQ(source->started, 1);
    EXPECT_EQ(target->dropped, QStringLiteral("dragged"));
    EXPECT_FALSE(r.value(QStringLiteral("isError")).toBool()) << resultText(r).toStdString();
    EXPECT_TRUE(resultText(r).startsWith(QStringLiteral("Dragged"))) << resultText(r).toStdString();
    // Design 0134: the reply says the application started a drag, and where it went.
    EXPECT_TRUE(resultText(r).contains(
            QStringLiteral("The application started a drag (QDrag); dropped on @")))
            << resultText(r).toStdString();
    EXPECT_TRUE(resultText(r).contains(QStringLiteral("QWidget#dropTarget, accepted (copy).")))
            << resultText(r).toStdString();
    const QJsonObject drag = r.value(QStringLiteral("structuredContent"))
                                     .toObject()
                                     .value(QStringLiteral("drag"))
                                     .toObject();
    EXPECT_TRUE(drag.value(QStringLiteral("started")).toBool());
    EXPECT_EQ(drag.value(QStringLiteral("droppedOn")).toString(), ObjectTree::idFor(target));
    EXPECT_TRUE(drag.value(QStringLiteral("accepted")).toBool());
    EXPECT_EQ(drag.value(QStringLiteral("action")).toString(), QStringLiteral("copy"));
}

namespace {

/// @brief A spot that, once a drag has stayed over it for 300 ms, shows a drop target that
///        was hidden: as a folder's arrow opens its menu in a file manager.
class OpensOnHover : public QWidget
{
public:
    /// @brief A spot in @p parent that shows @p shows.
    OpensOnHover(QWidget *parent, QWidget *shows) : QWidget(parent), m_shows(shows)
    {
        setAcceptDrops(true);
        m_timer.setSingleShot(true);
        m_timer.setInterval(300);
        QObject::connect(&m_timer, &QTimer::timeout, m_shows, &QWidget::show);
    }

protected:
    /// @brief Starts the timer.
    void dragEnterEvent(QDragEnterEvent *e) override
    {
        e->acceptProposedAction();
        m_timer.start();
    }
    /// @brief Stops it.
    void dragLeaveEvent(QDragLeaveEvent * /*e*/) override { m_timer.stop(); }

private:
    QWidget *m_shows; ///< What a hover shows.
    QTimer m_timer; ///< The hover's time.
};

} // namespace

// Design 0134: a drag that holds still over a point lets the application react meanwhile,
// inside the application's own drag loop, and goes on to a target that appeared.
TEST_F(GuiTest, ADragHoldsOverAPointAndDropsOnWhatAppeared)
{
    if (QGuiApplication::platformName() == QLatin1StringView("offscreen"))
        GTEST_SKIP() << "offscreen's drag ends at once; ctest runs this on minimal too";
    QWidget window;
    window.setWindowTitle(QStringLiteral("Hold Window"));
    window.resize(400, 300);
    auto *source = new DragSource(&window);
    source->setObjectName(QStringLiteral("dragSource"));
    source->setGeometry(10, 10, 100, 100);
    auto *target = new DropTarget(&window);
    target->setObjectName(QStringLiteral("appears"));
    target->setGeometry(250, 150, 100, 100);
    target->hide();
    auto *spot = new OpensOnHover(&window, target);
    spot->setObjectName(QStringLiteral("spot"));
    spot->setGeometry(250, 10, 100, 100);
    window.show();
    ASSERT_TRUE(QTest::qWaitForWindowExposed(&window));

    QTimer giveUp;
    giveUp.setSingleShot(true);
    QObject::connect(&giveUp, &QTimer::timeout, [] { QDrag::cancel(); });
    giveUp.start(5000);
    QElapsedTimer took;
    took.start();
    const QJsonObject r =
            call(QStringLiteral("input_drag"),
                 { { QStringLiteral("object"), QStringLiteral("dragSource") },
                   { QStringLiteral("via"),
                     QJsonArray{ QJsonObject{ { QStringLiteral("object"), QStringLiteral("spot") },
                                              { QStringLiteral("holdMs"), 600 } } } },
                   { QStringLiteral("toX"), 300 },
                   { QStringLiteral("toY"), 200 } });
    giveUp.stop();
    EXPECT_GE(took.elapsed(), 600);
    EXPECT_EQ(source->started, 1);
    EXPECT_EQ(target->dropped, QStringLiteral("dragged"));
    const QString text = resultText(r);
    EXPECT_FALSE(r.value(QStringLiteral("isError")).toBool()) << text.toStdString();
    EXPECT_TRUE(text.startsWith(QStringLiteral("Dragged"))) << text.toStdString();
    EXPECT_TRUE(text.contains(QStringLiteral("\nHeld 600 ms at "))) << text.toStdString();
    EXPECT_TRUE(text.contains(QStringLiteral("QWidget#appears, accepted (copy).")))
            << text.toStdString();
}

// Design 0134: a drag that isn't the application's drag says so, and a hold works without
// a drag loop too.
TEST_F(GuiTest, ADragWithoutAQDragSaysSoAndHolds)
{
    QElapsedTimer took;
    took.start();
    const QJsonObject r = call(QStringLiteral("input_drag"),
                               { { QStringLiteral("object"), QStringLiteral("slider") },
                                 { QStringLiteral("via"),
                                   QJsonArray{ QJsonObject{ { QStringLiteral("x"), 5 },
                                                            { QStringLiteral("y"), 5 },
                                                            { QStringLiteral("holdMs"), 300 } } } },
                                 { QStringLiteral("toObject"), QStringLiteral("slider") } });
    EXPECT_GE(took.elapsed(), 300);
    const QString text = resultText(r);
    EXPECT_FALSE(r.value(QStringLiteral("isError")).toBool()) << text.toStdString();
    EXPECT_TRUE(text.contains(QStringLiteral("\nHeld 300 ms at (5, 5)"))) << text.toStdString();
    EXPECT_TRUE(text.contains(QStringLiteral("\nNo QDrag started"))) << text.toStdString();
    EXPECT_FALSE(r.value(QStringLiteral("structuredContent"))
                         .toObject()
                         .value(QStringLiteral("drag"))
                         .toObject()
                         .value(QStringLiteral("started"))
                         .toBool());
    // Nothing is left pressed.
    EXPECT_EQ(QGuiApplication::mouseButtons(), Qt::NoButton);
}

// Design 0134: bad points are refused before anything is pressed.
TEST_F(GuiTest, ADragRefusesBadViaPoints)
{
    const auto error = [&](const QJsonValue &via) {
        const QJsonObject r = call(QStringLiteral("input_drag"),
                                   { { QStringLiteral("object"), QStringLiteral("slider") },
                                     { QStringLiteral("via"), via },
                                     { QStringLiteral("toObject"), QStringLiteral("slider") } });
        EXPECT_TRUE(r.value(QStringLiteral("isError")).toBool());
        return resultText(r);
    };
    EXPECT_FALSE(error(QStringLiteral("spot")).isEmpty()); // the schema refuses it
    QJsonArray many;
    for (int i = 0; i < 11; ++i)
        many.append(QJsonObject{ { QStringLiteral("x"), 1 }, { QStringLiteral("y"), 1 } });
    EXPECT_TRUE(error(many).contains(QStringLiteral("at most 10 points")));
    EXPECT_TRUE(error(QJsonArray{ QJsonObject{
                              { QStringLiteral("object"), QStringLiteral("noSuchThing") } } })
                        .startsWith(QStringLiteral("via[0]: ")));
    EXPECT_EQ(QGuiApplication::mouseButtons(), Qt::NoButton);
}

namespace {

/// @brief A menu that takes a drop of text on an entry, and is deleted after it: as a file
///        manager's folder menu.
class DropMenu : public QMenu
{
public:
    /// @brief A menu of @p parent that writes the entry a drop was on to @p droppedOn.
    DropMenu(QWidget *parent, QString *droppedOn) : QMenu(parent), m_droppedOn(droppedOn)
    {
        setAcceptDrops(true);
    }

protected:
    /// @brief Takes any drag.
    void dragEnterEvent(QDragEnterEvent *e) override { e->acceptProposedAction(); }
    /// @brief Takes any drag, wherever it moves.
    void dragMoveEvent(QDragMoveEvent *e) override { e->acceptProposedAction(); }
    /// @brief Keeps the entry the drop was on.
    void dropEvent(QDropEvent *e) override
    {
        if (const QAction *a = actionAt(e->position().toPoint()))
            *m_droppedOn = a->text();
        e->acceptProposedAction();
        deleteLater();
    }

private:
    QString *m_droppedOn; ///< Where the entry a drop was on is written.
};

/// @brief A spot that, once a drag has stayed over it for 300 ms, opens a menu to the right
///        of its window: as a location bar's arrow opens its folder menu.
class OpensMenuOnHover : public QWidget
{
public:
    /// @brief A spot in @p parent that opens @p opens.
    OpensMenuOnHover(QWidget *parent, QMenu *opens) : QWidget(parent), m_menu(opens)
    {
        setAcceptDrops(true);
        m_timer.setSingleShot(true);
        m_timer.setInterval(300);
        QObject::connect(&m_timer, &QTimer::timeout, this, [this] {
            m_menu->popup(window()->mapToGlobal(QPoint(window()->width() + 20, 0)));
        });
    }

protected:
    /// @brief Starts the timer.
    void dragEnterEvent(QDragEnterEvent *e) override
    {
        e->acceptProposedAction();
        m_timer.start();
    }
    /// @brief Stops it.
    void dragLeaveEvent(QDragLeaveEvent * /*e*/) override { m_timer.stop(); }

private:
    QMenu *m_menu; ///< What a hover opens.
    QTimer m_timer; ///< The hover's time.
};

/// @brief A widget that, 200 ms after a press, shows a window: as a button that opens a
///        popup while it is held. It keeps where the release was, on the screen.
class OpensWindowOnPress : public QWidget
{
public:
    /// @brief A widget in @p parent that shows @p opens.
    OpensWindowOnPress(QWidget *parent, QWindow *opens) : QWidget(parent), m_opens(opens) { }
    QPointF releasedAt; ///< Where the release was, in screen coordinates.
    bool released = false; ///< Whether there was one.

protected:
    /// @brief Shows the window in 200 ms.
    void mousePressEvent(QMouseEvent * /*e*/) override
    {
        QTimer::singleShot(200, this, [this] { m_opens->show(); });
    }
    /// @brief Keeps where the release was.
    void mouseReleaseEvent(QMouseEvent *e) override
    {
        releasedAt = e->globalPosition();
        released = true;
    }

private:
    QWindow *m_opens; ///< What a press opens.
};

} // namespace

// Design 0144: a drag holds over a spot until a menu opens, then drops on an entry of the
// menu, named before the menu existed, outside the drag's window.
TEST_F(GuiTest, ADragDropsOnAnEntryOfAMenuItOpens)
{
    if (QGuiApplication::platformName() == QLatin1StringView("offscreen"))
        GTEST_SKIP() << "offscreen's drag ends at once; ctest runs this on minimal too";
    QWidget window;
    window.setWindowTitle(QStringLiteral("Menu Drag Window"));
    window.resize(400, 300);
    auto *source = new DragSource(&window);
    source->setObjectName(QStringLiteral("dragSource"));
    source->setGeometry(10, 10, 100, 100);
    QString droppedOn;
    const QPointer<DropMenu> folders = new DropMenu(&window, &droppedOn);
    folders->addAction(QStringLiteral("Home"));
    QAction *documents = folders->addAction(QStringLiteral("Documents"));
    documents->setObjectName(QStringLiteral("documentsEntry"));
    auto *arrow = new OpensMenuOnHover(&window, folders);
    arrow->setObjectName(QStringLiteral("arrow"));
    arrow->setGeometry(250, 10, 100, 100);
    window.show();
    ASSERT_TRUE(QTest::qWaitForWindowExposed(&window));

    QTimer giveUp;
    giveUp.setSingleShot(true);
    QObject::connect(&giveUp, &QTimer::timeout, [] { QDrag::cancel(); });
    giveUp.start(5000);
    const QJsonObject r =
            call(QStringLiteral("input_drag"),
                 { { QStringLiteral("object"), QStringLiteral("dragSource") },
                   { QStringLiteral("via"),
                     QJsonArray{ QJsonObject{ { QStringLiteral("object"), QStringLiteral("arrow") },
                                              { QStringLiteral("holdMs"), 600 } } } },
                   { QStringLiteral("toObject"), QStringLiteral("documentsEntry") } });
    giveUp.stop();
    const QString text = resultText(r);
    EXPECT_EQ(source->started, 1);
    EXPECT_EQ(droppedOn, QStringLiteral("Documents")) << text.toStdString();
    // The menu was deleted after the drop: the reply names it as it was when reached.
    EXPECT_TRUE(text.contains(QStringLiteral(" QMenu (closed since); now over ")))
            << text.toStdString();
    EXPECT_FALSE(r.value(QStringLiteral("isError")).toBool()) << text.toStdString();
    EXPECT_TRUE(text.startsWith(QStringLiteral("Dragged"))) << text.toStdString();
    EXPECT_TRUE(text.contains(QStringLiteral("\nHeld 600 ms at "))) << text.toStdString();
    EXPECT_EQ(QGuiApplication::mouseButtons(), Qt::NoButton);
    EXPECT_TRUE(folders.isNull());
}

// Design 0145: the menu is made again each time, and the actions of the last one are kept,
// as Dolphin's location bar does. The same drag finds the open menu's entry both times.
TEST_F(GuiTest, ADragFindsTheOpenMenusEntryAmongOldOnes)
{
    if (QGuiApplication::platformName() == QLatin1StringView("offscreen"))
        GTEST_SKIP() << "offscreen's drag ends at once; ctest runs this on minimal too";
    QWidget window;
    window.setWindowTitle(QStringLiteral("Menu Drag Window"));
    window.resize(400, 300);
    auto *source = new DragSource(&window);
    source->setObjectName(QStringLiteral("dragSource"));
    source->setGeometry(10, 10, 100, 100);
    window.show();
    ASSERT_TRUE(QTest::qWaitForWindowExposed(&window));

    QTimer giveUp;
    giveUp.setSingleShot(true);
    QObject::connect(&giveUp, &QTimer::timeout, [] { QDrag::cancel(); });
    for (int run = 1; run <= 3; ++run) {
        QString droppedOn;
        auto *folders = new DropMenu(&window, &droppedOn);
        folders->addAction(new QAction(QStringLiteral("target2"), source)); // outlives the menu
        OpensMenuOnHover arrow(&window, folders);
        arrow.setObjectName(QStringLiteral("arrow"));
        arrow.setGeometry(250, 10, 100, 100);
        arrow.show();
        giveUp.start(5000);
        const QJsonObject r = call(
                QStringLiteral("input_drag"),
                { { QStringLiteral("object"), QStringLiteral("dragSource") },
                  { QStringLiteral("via"),
                    QJsonArray{ QJsonObject{ { QStringLiteral("object"), QStringLiteral("arrow") },
                                             { QStringLiteral("holdMs"), 600 } } } },
                  { QStringLiteral("toObject"), QStringLiteral("QAction[text=target2]") } });
        giveUp.stop();
        EXPECT_FALSE(r.value(QStringLiteral("isError")).toBool())
                << run << ": " << resultText(r).toStdString();
        EXPECT_EQ(droppedOn, QStringLiteral("target2"))
                << run << ": " << resultText(r).toStdString();
        // One note, of the entry used, and none of the old ones found when the call started.
        EXPECT_EQ(resultText(r).count(QStringLiteral("Note: 'QAction[text=target2]' matched")),
                  run == 1 ? 0 : 1)
                << run << ": " << resultText(r).toStdString();
        EXPECT_EQ(resultText(r).contains(QStringLiteral(", the first one on screen.")), run > 1)
                << run << ": " << resultText(r).toStdString();
    }
    EXPECT_EQ(source->findChildren<QAction *>().size(), 3);
}

// Design 0144: the end is in a Qt Quick window that opens while the button is held, a
// transient window of the drag's; the release goes to the drag's window, over that point.
TEST_F(GuiTest, ADragEndsInAWindowThatOpensDuringIt)
{
    QWidget window;
    window.setWindowTitle(QStringLiteral("Press Window"));
    window.resize(300, 200);
    window.show();
    ASSERT_TRUE(QTest::qWaitForWindowExposed(&window));
    QQuickWindow tools;
    tools.setTitle(QStringLiteral("Tools"));
    tools.setFlags(Qt::Tool);
    tools.setTransientParent(window.windowHandle());
    tools.setGeometry(window.geometry().right() + 40, window.geometry().top(), 120, 80);
    QQuickItem entry(tools.contentItem());
    entry.setObjectName(QStringLiteral("toolEntry"));
    entry.setPosition(QPointF(20, 20));
    entry.setSize(QSizeF(40, 30));
    auto *opener = new OpensWindowOnPress(&window, &tools);
    opener->setObjectName(QStringLiteral("opener"));
    opener->setGeometry(10, 10, 100, 100);
    opener->show();

    const QJsonObject r = call(QStringLiteral("input_drag"),
                               { { QStringLiteral("object"), QStringLiteral("opener") },
                                 { QStringLiteral("via"),
                                   QJsonArray{ QJsonObject{ { QStringLiteral("x"), 150 },
                                                            { QStringLiteral("y"), 60 },
                                                            { QStringLiteral("holdMs"), 400 } } } },
                                 { QStringLiteral("toObject"), QStringLiteral("toolEntry") } });
    const QString text = resultText(r);
    EXPECT_FALSE(r.value(QStringLiteral("isError")).toBool()) << text.toStdString();
    ASSERT_TRUE(opener->released) << text.toStdString();
    const QPointF expected = tools.mapToGlobal(QPointF(40, 35));
    EXPECT_NEAR(opener->releasedAt.x(), expected.x(), 1) << text.toStdString();
    EXPECT_NEAR(opener->releasedAt.y(), expected.y(), 1) << text.toStdString();
    EXPECT_TRUE(text.contains(QStringLiteral("\"Tools\""))) << text.toStdString();
    EXPECT_EQ(QGuiApplication::mouseButtons(), Qt::NoButton);
}

// Design 0144: a point that never appears cancels the application's drag with Escape, so
// nothing is dropped where the agent didn't aim, and the call fails.
TEST_F(GuiTest, ADragWhosePointNeverAppearsIsCancelled)
{
    if (QGuiApplication::platformName() == QLatin1StringView("offscreen"))
        GTEST_SKIP() << "offscreen's drag ends at once; ctest runs this on minimal too";
    QWidget window;
    window.setWindowTitle(QStringLiteral("Cancel Window"));
    window.resize(400, 200);
    auto *source = new DragSource(&window);
    source->setObjectName(QStringLiteral("dragSource"));
    source->setGeometry(10, 10, 100, 100);
    auto *spot = new DropTarget(&window);
    spot->setObjectName(QStringLiteral("spot"));
    spot->setGeometry(250, 10, 100, 100);
    window.show();
    ASSERT_TRUE(QTest::qWaitForWindowExposed(&window));

    QTimer giveUp;
    giveUp.setSingleShot(true);
    QObject::connect(&giveUp, &QTimer::timeout, [] { QDrag::cancel(); });
    giveUp.start(5000);
    const QJsonObject r =
            call(QStringLiteral("input_drag"),
                 { { QStringLiteral("object"), QStringLiteral("dragSource") },
                   { QStringLiteral("via"),
                     QJsonArray{ QJsonObject{ { QStringLiteral("object"), QStringLiteral("spot") },
                                              { QStringLiteral("holdMs"), 300 } } } },
                   { QStringLiteral("toObject"), QStringLiteral("neverThere") } });
    const bool gaveUp = !giveUp.isActive();
    giveUp.stop();
    const QString text = resultText(r);
    EXPECT_FALSE(gaveUp) << text.toStdString();
    EXPECT_EQ(source->started, 1);
    EXPECT_TRUE(spot->dropped.isEmpty()) << text.toStdString();
    EXPECT_TRUE(r.value(QStringLiteral("isError")).toBool()) << text.toStdString();
    EXPECT_TRUE(text.contains(
            QStringLiteral("\nCancelled: the end wasn't found within 500 ms of reaching it: ")))
            << text.toStdString();
    EXPECT_TRUE(text.contains(QStringLiteral(" Pressed Escape to end the application's drag "
                                             "without a drop.")))
            << text.toStdString();
    EXPECT_TRUE(text.contains(QStringLiteral("it ended without a drop."))) << text.toStdString();
    EXPECT_EQ(r.value(QStringLiteral("structuredContent"))
                      .toObject()
                      .value(QStringLiteral("drag"))
                      .toObject()
                      .value(QStringLiteral("missing"))
                      .toString(),
              QStringLiteral("the end"));
    EXPECT_EQ(QGuiApplication::mouseButtons(), Qt::NoButton);
}

// Design 0144: without the application's drag, a point that never appears is cancelled
// with only the release, where the pointer is.
TEST_F(GuiTest, ADragWithoutAQDragWhosePointNeverAppearsIsReleased)
{
    QElapsedTimer took;
    took.start();
    const QJsonObject r = call(QStringLiteral("input_drag"),
                               { { QStringLiteral("object"), QStringLiteral("slider") },
                                 { QStringLiteral("via"),
                                   QJsonArray{ QJsonObject{ { QStringLiteral("x"), 5 },
                                                            { QStringLiteral("y"), 5 },
                                                            { QStringLiteral("holdMs"), 100 } } } },
                                 { QStringLiteral("toObject"), QStringLiteral("neverThere") } });
    EXPECT_GE(took.elapsed(), 600);
    const QString text = resultText(r);
    EXPECT_TRUE(r.value(QStringLiteral("isError")).toBool()) << text.toStdString();
    EXPECT_TRUE(text.startsWith(QStringLiteral("Pressed at "))) << text.toStdString();
    EXPECT_TRUE(text.contains(QStringLiteral(" and released at (5, 5) in "))) << text.toStdString();
    EXPECT_TRUE(text.contains(QStringLiteral("\nCancelled: the end wasn't found")))
            << text.toStdString();
    EXPECT_FALSE(text.contains(QStringLiteral("Escape"))) << text.toStdString();
    EXPECT_EQ(QGuiApplication::mouseButtons(), Qt::NoButton);
}

namespace {

/// @brief A widget that does something once, on its first move with the button held.
class ActsOnDrag : public QWidget
{
public:
    /// @brief A widget in @p parent that does @p act.
    ActsOnDrag(QWidget *parent, std::function<void()> act) : QWidget(parent), m_act(std::move(act))
    {
    }
    int releases = 0; ///< Releases it got.
    int moves = 0; ///< Moves with the button held it got.

protected:
    /// @brief Takes the press, so that the moves come here.
    void mousePressEvent(QMouseEvent *e) override { e->accept(); }
    /// @brief Counts, and acts the first time.
    void mouseMoveEvent(QMouseEvent *e) override
    {
        if (!(e->buttons() & Qt::LeftButton))
            return;
        if (++moves == 1 && m_act)
            m_act();
    }
    /// @brief Counts.
    void mouseReleaseEvent(QMouseEvent * /*e*/) override { ++releases; }

private:
    std::function<void()> m_act; ///< What it does.
};

/// @brief input_drag's arguments: from @p object, over (200, 100) for @p holdMs, to (250, 150).
QJsonObject heldDrag(const QString &object, int holdMs)
{
    return { { QStringLiteral("object"), object },
             { QStringLiteral("via"),
               QJsonArray{ QJsonObject{ { QStringLiteral("x"), 200 },
                                        { QStringLiteral("y"), 100 },
                                        { QStringLiteral("holdMs"), holdMs } } } },
             { QStringLiteral("toX"), 250 },
             { QStringLiteral("toY"), 150 } };
}

} // namespace

// The review of 1.21.0: the application's drag may end while Sonde holds still in its loop,
// as when the person presses Escape. The hold goes on to its end, and then the rest.
TEST_F(GuiTest, AHoldOutlivesTheApplicationsDrag)
{
    if (QGuiApplication::platformName() == QLatin1StringView("offscreen"))
        GTEST_SKIP() << "offscreen's drag ends at once; ctest runs this on minimal too";
    QWidget window;
    window.resize(400, 200);
    auto *source = new DragSource(&window);
    source->setObjectName(QStringLiteral("dragSource"));
    source->setGeometry(10, 10, 100, 100);
    window.show();
    ASSERT_TRUE(QTest::qWaitForWindowExposed(&window));
    for (const int endsAfter : { 100, 370 }) {
        QTimer::singleShot(endsAfter, &window, [] { QDrag::cancel(); });
        QElapsedTimer took;
        took.start();
        const QJsonObject r =
                call(QStringLiteral("input_drag"), heldDrag(QStringLiteral("dragSource"), 400));
        EXPECT_GE(took.elapsed(), 400);
        EXPECT_FALSE(r.value(QStringLiteral("isError")).toBool()) << resultText(r).toStdString();
        EXPECT_EQ(QGuiApplication::mouseButtons(), Qt::NoButton);
        QTest::qWait(400); // a timer left behind would fire now
    }
}

// The review of 1.21.0: the same while a point that isn't there is looked for.
TEST_F(GuiTest, ALookupOutlivesTheApplicationsDrag)
{
    if (QGuiApplication::platformName() == QLatin1StringView("offscreen"))
        GTEST_SKIP() << "offscreen's drag ends at once; ctest runs this on minimal too";
    QWidget window;
    window.resize(400, 200);
    auto *source = new DragSource(&window);
    source->setObjectName(QStringLiteral("dragSource"));
    source->setGeometry(10, 10, 100, 100);
    window.show();
    ASSERT_TRUE(QTest::qWaitForWindowExposed(&window));
    QTimer::singleShot(350, &window, [] { QDrag::cancel(); });
    QJsonObject args = heldDrag(QStringLiteral("dragSource"), 100);
    args.remove(QStringLiteral("toX"));
    args.remove(QStringLiteral("toY"));
    args.insert(QStringLiteral("toObject"), QStringLiteral("neverThere"));
    const QJsonObject r = call(QStringLiteral("input_drag"), args);
    EXPECT_TRUE(resultText(r).contains(QStringLiteral("\nCancelled: the end wasn't found")))
            << resultText(r).toStdString();
    EXPECT_EQ(QGuiApplication::mouseButtons(), Qt::NoButton);
    QTest::qWait(400);
}

// The review of 1.21.0: a handler that runs events itself, without a loop of its own, lets
// the rest of the drag be delivered inside it; the drag still ends once.
TEST_F(GuiTest, ADragSurvivesAHandlerThatProcessesEvents)
{
    QWidget window;
    window.resize(400, 200);
    ActsOnDrag *source = nullptr;
    source = new ActsOnDrag(&window, [&source] {
        // Until the rest of the drag was delivered from inside this loop.
        QElapsedTimer busy;
        busy.start();
        while (source->releases == 0 && busy.elapsed() < 5000)
            QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
    });
    source->setObjectName(QStringLiteral("busySource"));
    source->setGeometry(10, 10, 100, 100);
    window.show();
    ASSERT_TRUE(QTest::qWaitForWindowExposed(&window));
    const QJsonObject r = call(QStringLiteral("input_drag"),
                               { { QStringLiteral("object"), QStringLiteral("busySource") },
                                 { QStringLiteral("toX"), 250 },
                                 { QStringLiteral("toY"), 150 },
                                 // Long: a handler that runs over it gets the early answer.
                                 { QStringLiteral("settleMs"), 2000 } });
    EXPECT_FALSE(r.value(QStringLiteral("isError")).toBool()) << resultText(r).toStdString();
    EXPECT_TRUE(resultText(r).startsWith(QStringLiteral("Dragged"))) << resultText(r).toStdString();
    EXPECT_EQ(source->releases, 1);
    EXPECT_EQ(QGuiApplication::mouseButtons(), Qt::NoButton);
}

// The review of 1.21.0: a menu opened with exec() while the drag holds runs the rest of the
// drag in its loop, and the call is answered.
TEST_F(GuiTest, ADragIsAnsweredWhenAMenusLoopRunsTheRest)
{
    QWidget window;
    window.resize(400, 200);
    QMenu popup(&window);
    popup.addAction(QStringLiteral("Entry"));
    auto *source = new ActsOnDrag(&window, [&] {
        QTimer::singleShot(50, &window, [&] { popup.exec(window.mapToGlobal(QPoint(300, 10))); });
    });
    source->setObjectName(QStringLiteral("menuSource"));
    source->setGeometry(10, 10, 100, 100);
    window.show();
    ASSERT_TRUE(QTest::qWaitForWindowExposed(&window));
    QTimer::singleShot(3000, &popup, &QWidget::close);
    QJsonObject args = heldDrag(QStringLiteral("menuSource"), 300);
    args.insert(QStringLiteral("modifiers"), QJsonArray{ QStringLiteral("shift") });
    const QJsonObject r = call(QStringLiteral("input_drag"), args);
    EXPECT_FALSE(r.value(QStringLiteral("isError")).toBool()) << resultText(r).toStdString();
    popup.close();
    EXPECT_TRUE(waitUntil([] { return QGuiApplication::mouseButtons() == Qt::NoButton; }, 2000));
    EXPECT_TRUE(
            waitUntil([] { return QGuiApplication::keyboardModifiers() == Qt::NoModifier; }, 2000));
}

// The review of 1.21.0: a modal dialog that opens while the drag holds gets the call answered
// at once; the rest of the drag waits for it to close, and the button isn't left down.
TEST_F(GuiTest, ADragWaitsForADialogThatOpensDuringAHold)
{
    QWidget window;
    window.resize(400, 200);
    QDialog question(&window);
    question.setWindowTitle(QStringLiteral("Changed on disk"));
    auto *source = new ActsOnDrag(
            &window, [&] { QTimer::singleShot(50, &window, [&] { question.exec(); }); });
    source->setObjectName(QStringLiteral("dialogSource"));
    source->setGeometry(10, 10, 100, 100);
    window.show();
    ASSERT_TRUE(QTest::qWaitForWindowExposed(&window));
    // exec() runs on top of this test's own wait for the reply, so look from inside it.
    bool open = false;
    Qt::MouseButtons heldMeanwhile = Qt::NoButton;
    QTimer::singleShot(1000, &question, [&] {
        open = question.isVisible();
        heldMeanwhile = QGuiApplication::mouseButtons();
        question.reject();
    });
    const QJsonObject r =
            call(QStringLiteral("input_drag"), heldDrag(QStringLiteral("dialogSource"), 200));
    EXPECT_TRUE(open);
    EXPECT_EQ(heldMeanwhile, Qt::LeftButton);
    EXPECT_TRUE(resultText(r).contains(QStringLiteral("Changed on disk")))
            << resultText(r).toStdString();
    EXPECT_TRUE(waitUntil([] { return QGuiApplication::mouseButtons() == Qt::NoButton; }, 2000));
}

// The review of 1.21.0: a dialog a move opens without a loop of its own blocks the window:
// the rest of the drag, the release too, waits for it to close instead of being lost.
TEST_F(GuiTest, ADragWaitsForADialogAMoveOpens)
{
    QWidget window;
    window.resize(400, 200);
    QDialog question(&window);
    question.setWindowTitle(QStringLiteral("Really?"));
    question.setModal(true);
    auto *source = new ActsOnDrag(&window, [&] { question.show(); });
    source->setObjectName(QStringLiteral("askingSource"));
    source->setGeometry(10, 10, 100, 100);
    window.show();
    ASSERT_TRUE(QTest::qWaitForWindowExposed(&window));
    const QJsonObject r = call(QStringLiteral("input_drag"),
                               { { QStringLiteral("object"), QStringLiteral("askingSource") },
                                 { QStringLiteral("toX"), 250 },
                                 { QStringLiteral("toY"), 150 } });
    EXPECT_TRUE(resultText(r).contains(QStringLiteral("Really?"))) << resultText(r).toStdString();
    EXPECT_EQ(source->moves, 1);
    EXPECT_EQ(QGuiApplication::mouseButtons(), Qt::LeftButton);
    question.close();
    EXPECT_TRUE(waitUntil([] { return QGuiApplication::mouseButtons() == Qt::NoButton; }, 2000));
}

// The review of 1.21.0: a cancelled call ends the drag where the pointer is, at once, with
// nothing dropped at its end.
TEST_F(GuiTest, ACancelledDragDropsNothing)
{
    QWidget window;
    window.resize(400, 200);
    auto *source = new DragSource(&window);
    source->setObjectName(QStringLiteral("dragSource"));
    source->setGeometry(10, 10, 100, 100);
    auto *target = new DropTarget(&window);
    target->setGeometry(150, 0, 250, 200); // under the hold and the end
    window.show();
    ASSERT_TRUE(QTest::qWaitForWindowExposed(&window));
    QElapsedTimer took;
    took.start();
    const int id = client->sendRequest(
            QStringLiteral("tools/call"),
            { { QStringLiteral("name"), QStringLiteral("input_drag") },
              { QStringLiteral("arguments"), heldDrag(QStringLiteral("dragSource"), 8000) } });
    // From a timer: the application's drag loop runs on top of this test's own waits.
    QTimer::singleShot(600, &window, [&] {
        client->notify(QStringLiteral("notifications/cancelled"),
                       { { QStringLiteral("requestId"), id } });
    });
    QTest::qWait(1500);
    EXPECT_LT(took.elapsed(), 6000); // not the whole hold
    EXPECT_GT(source->started, 0);
    EXPECT_TRUE(target->dropped.isEmpty()) << target->dropped.toStdString();
    EXPECT_EQ(QGuiApplication::mouseButtons(), Qt::NoButton);
}

// The review of 1.21.0: another pointer tool is refused while a drag holds the button, and
// works after it.
TEST_F(GuiTest, AClickIsRefusedWhileADragHolds)
{
    const int id = client->sendRequest(
            QStringLiteral("tools/call"),
            { { QStringLiteral("name"), QStringLiteral("input_drag") },
              { QStringLiteral("arguments"), heldDrag(QStringLiteral("slider"), 700) } });
    ASSERT_TRUE(waitUntil([] { return QGuiApplication::mouseButtons() == Qt::LeftButton; }, 3000));
    const QJsonObject click{ { QStringLiteral("object"), QStringLiteral("button") } };
    const QJsonObject refused = call(QStringLiteral("input_click"), click);
    EXPECT_TRUE(refused.value(QStringLiteral("isError")).toBool());
    EXPECT_TRUE(resultText(refused).startsWith(QStringLiteral("An input_drag is holding")))
            << resultText(refused).toStdString();
    EXPECT_EQ(QGuiApplication::mouseButtons(), Qt::LeftButton);
    EXPECT_TRUE(fails(QStringLiteral("input_scroll"),
                      { { QStringLiteral("x"), 5 },
                        { QStringLiteral("y"), 5 },
                        { QStringLiteral("deltaY"), 1 } }));
    const QJsonObject r = client->waitForResponse(id).value(QStringLiteral("result")).toObject();
    EXPECT_FALSE(r.value(QStringLiteral("isError")).toBool()) << resultText(r).toStdString();
    EXPECT_FALSE(fails(QStringLiteral("input_click"), click));
}

// The review of 1.21.0: the note that a spec matched several objects, for a point found
// after a hold, when the tool's handler has returned.
TEST_F(GuiTest, ADragSaysWhichOfSeveralItFoundAfterAHold)
{
    QWidget window;
    window.resize(400, 200);
    QList<QWidget *> twins;
    for (int i = 0; i < 2; ++i) {
        auto *twin = new QWidget(&window);
        twin->setObjectName(QStringLiteral("twin"));
        twin->setGeometry(250, 20 + 80 * i, 50, 50);
        twin->hide();
        twins << twin;
    }
    auto *source = new ActsOnDrag(&window, [&] {
        for (QWidget *twin : std::as_const(twins))
            twin->show();
    });
    source->setObjectName(QStringLiteral("twinSource"));
    source->setGeometry(10, 10, 100, 100);
    window.show();
    ASSERT_TRUE(QTest::qWaitForWindowExposed(&window));
    QJsonObject args = heldDrag(QStringLiteral("twinSource"), 100);
    args.remove(QStringLiteral("toX"));
    args.remove(QStringLiteral("toY"));
    args.insert(QStringLiteral("toObject"), QStringLiteral("twin"));
    const QJsonObject r = call(QStringLiteral("input_drag"), args);
    EXPECT_FALSE(r.value(QStringLiteral("isError")).toBool()) << resultText(r).toStdString();
    EXPECT_EQ(resultText(r).count(QStringLiteral("Note: 'twin' matched 2 objects; used %1")
                                          .arg(ObjectTree::idFor(twins.first()))),
              1)
            << resultText(r).toStdString();
}

// Design 0144: a point that isn't there with no hold before it, or that is in a window
// that isn't the drag's, is still refused before anything is pressed.
TEST_F(GuiTest, ADragStillRefusesPointsBeforeThePress)
{
    QWidget other;
    other.setWindowTitle(QStringLiteral("Other Window"));
    auto *otherChild = new QWidget(&other);
    otherChild->setObjectName(QStringLiteral("otherChild"));
    otherChild->setGeometry(10, 10, 50, 50);
    other.resize(100, 100);
    other.show();
    ASSERT_TRUE(QTest::qWaitForWindowExposed(&other));
    const auto refused = [&](const QJsonObject &args) {
        const QJsonObject r = call(QStringLiteral("input_drag"), args);
        EXPECT_TRUE(r.value(QStringLiteral("isError")).toBool()) << resultText(r).toStdString();
        EXPECT_FALSE(resultText(r).contains(QStringLiteral("Cancelled")));
        return resultText(r);
    };
    const QJsonObject start{ { QStringLiteral("object"), QStringLiteral("slider") } };
    QJsonObject notThere = start;
    notThere.insert(QStringLiteral("toObject"), QStringLiteral("neverThere"));
    EXPECT_FALSE(refused(notThere).isEmpty());
    QJsonObject endElsewhere = start;
    endElsewhere.insert(QStringLiteral("toObject"), QStringLiteral("otherChild"));
    EXPECT_EQ(refused(endElsewhere), QStringLiteral("Start and end are in different windows"));
    QJsonObject viaElsewhere = start;
    viaElsewhere.insert(QStringLiteral("toObject"), QStringLiteral("slider"));
    viaElsewhere.insert(QStringLiteral("via"),
                        QJsonArray{ QJsonObject{ { QStringLiteral("holdMs"), 100 },
                                                 { QStringLiteral("x"), 5 },
                                                 { QStringLiteral("y"), 5 } },
                                    QJsonObject{ { QStringLiteral("object"),
                                                   QStringLiteral("otherChild") } } });
    EXPECT_EQ(refused(viaElsewhere), QStringLiteral("via[1] is in another window than the start"));
    EXPECT_EQ(QGuiApplication::mouseButtons(), Qt::NoButton);
}

namespace {

/// @brief The structured content's `drag` of an input_drag reply.
QJsonObject dragFields(const QJsonObject &r)
{
    return r.value(QStringLiteral("structuredContent"))
            .toObject()
            .value(QStringLiteral("drag"))
            .toObject();
}

/// @brief A widget that, when pressed, gives the mouse to another: as a popup that opens on
///        a press takes the moves after it.
class GivesTheMouseAway : public QWidget
{
public:
    /// @brief A widget in @p parent that gives the mouse to @p to.
    GivesTheMouseAway(QWidget *parent, QWidget *to) : QWidget(parent), m_to(to) { }

protected:
    /// @brief Takes the press, and gives the mouse away.
    void mousePressEvent(QMouseEvent *e) override
    {
        e->accept();
        m_to->grabMouse();
    }

private:
    QWidget *m_to; ///< Who gets the mouse.
};

/// @brief A widget that takes the mouse it is given, and lets it go on the release.
class TakesTheMouse : public QWidget
{
public:
    using QWidget::QWidget;

protected:
    /// @brief Takes the moves.
    void mouseMoveEvent(QMouseEvent *e) override { e->accept(); }
    /// @brief Lets the mouse go.
    void mouseReleaseEvent(QMouseEvent *e) override
    {
        e->accept();
        releaseMouse();
    }
};

} // namespace

// Design 0140: when no QDrag started, the reply names the first of a drag's needs that
// Sonde's events didn't meet. Moves shorter than the drag distance:
TEST_F(GuiTest, NoDragSaysTheMovesWereTooShort)
{
    QWidget window;
    window.setObjectName(QStringLiteral("shortDragWindow"));
    window.resize(200, 200);
    auto *source = new DragSource(&window);
    source->setObjectName(QStringLiteral("dragSource"));
    source->setGeometry(10, 10, 150, 150);
    window.show();
    ASSERT_TRUE(QTest::qWaitForWindowExposed(&window));

    const int distance = QGuiApplication::styleHints()->startDragDistance();
    QJsonObject args = centerOf(source);
    const int x = args.value(QStringLiteral("x")).toInt();
    const int y = args.value(QStringLiteral("y")).toInt();
    args.insert(QStringLiteral("toX"), x + 1);
    args.insert(QStringLiteral("toY"), y + 2);
    const QJsonObject r = call(QStringLiteral("input_drag"), args);
    const QString text = resultText(r);
    EXPECT_EQ(source->started, 0);
    EXPECT_TRUE(text.contains(QStringLiteral("\nNo QDrag started: the moves went 3 px from the "
                                             "press; a drag needs %1 (the platform's drag "
                                             "distance).")
                                      .arg(distance)))
            << text.toStdString();
    const QJsonObject drag = dragFields(r);
    EXPECT_FALSE(drag.value(QStringLiteral("started")).toBool());
    EXPECT_EQ(drag.value(QStringLiteral("pressTakenBy")).toString(), ObjectTree::idFor(source));
    EXPECT_EQ(drag.value(QStringLiteral("movesTo")).toString(), ObjectTree::idFor(source));
    EXPECT_TRUE(drag.value(QStringLiteral("buttonHeld")).toBool());
    EXPECT_EQ(drag.value(QStringLiteral("distance")).toInt(), 3);
    EXPECT_EQ(drag.value(QStringLiteral("dragDistance")).toInt(), distance);
}

// Design 0140: moves that went to another object than the one that took the press.
TEST_F(GuiTest, NoDragSaysWhereTheMovesWent)
{
    QWidget window;
    window.setObjectName(QStringLiteral("grabWindow"));
    window.resize(300, 200);
    auto *taker = new TakesTheMouse(&window);
    taker->setObjectName(QStringLiteral("taker"));
    taker->setGeometry(160, 10, 100, 100);
    auto *giver = new GivesTheMouseAway(&window, taker);
    giver->setObjectName(QStringLiteral("giver"));
    giver->setGeometry(10, 10, 100, 100);
    window.show();
    ASSERT_TRUE(QTest::qWaitForWindowExposed(&window));

    const QJsonObject r = call(QStringLiteral("input_drag"),
                               { { QStringLiteral("object"), QStringLiteral("giver") },
                                 { QStringLiteral("toX"), 100 },
                                 { QStringLiteral("toY"), 100 } });
    const QString text = resultText(r);
    EXPECT_TRUE(text.contains(QStringLiteral("\nNo QDrag started: the moves with the button held "
                                             "went to ")))
            << text.toStdString();
    EXPECT_TRUE(text.contains(QStringLiteral("QWidget#taker, not to "))) << text.toStdString();
    EXPECT_TRUE(text.contains(QStringLiteral("QWidget#giver, which got the press.")))
            << text.toStdString();
    const QJsonObject drag = dragFields(r);
    EXPECT_EQ(drag.value(QStringLiteral("pressTakenBy")).toString(), ObjectTree::idFor(giver));
    EXPECT_EQ(drag.value(QStringLiteral("movesTo")).toString(), ObjectTree::idFor(taker));
    EXPECT_EQ(QWidget::mouseGrabber(), nullptr);
}

// Design 0140: a press that reached no object, only the window.
TEST_F(GuiTest, NoDragSaysThePressReachedNoObject)
{
    QWindow window;
    window.setObjectName(QStringLiteral("bareWindow"));
    window.resize(200, 200);
    window.show();
    ASSERT_TRUE(QTest::qWaitForWindowExposed(&window));

    const QJsonObject r = call(QStringLiteral("input_drag"),
                               { { QStringLiteral("window"), QStringLiteral("bareWindow") },
                                 { QStringLiteral("x"), 20 },
                                 { QStringLiteral("y"), 20 },
                                 { QStringLiteral("toX"), 150 },
                                 { QStringLiteral("toY"), 150 } });
    const QString text = resultText(r);
    EXPECT_TRUE(text.contains(
            QStringLiteral("\nNo QDrag started: the press reached no object, only the window.")))
            << text.toStdString();
    EXPECT_FALSE(dragFields(r).contains(QStringLiteral("pressTakenBy")));
}

namespace {

/// @brief A widget that starts a drag with no source past the drag distance, as KDE's item
///        views do when QApplication::activeWindow() is null.
class SourcelessDragSource : public QWidget
{
public:
    using QWidget::QWidget;

protected:
    /// @brief Takes the press.
    void mousePressEvent(QMouseEvent *e) override
    {
        e->accept();
        m_pressedAt = e->position();
    }
    /// @brief Starts the drag with no parent; Qt ignores it.
    void mouseMoveEvent(QMouseEvent *e) override
    {
        if ((e->position() - m_pressedAt).manhattanLength() < QApplication::startDragDistance())
            return;
        auto *drag = new QDrag(nullptr);
        auto *mime = new QMimeData;
        mime->setText(QStringLiteral("dragged"));
        drag->setMimeData(mime);
        drag->exec(Qt::CopyAction);
    }

private:
    QPointF m_pressedAt; ///< Where the button went down.
};

} // namespace

// Design 0140's implementation: a QDrag with no source, which Qt ignores, is reported as one.
TEST_F(GuiTest, NoDragSaysTheQDragHadNoSource)
{
    QWidget window;
    window.setObjectName(QStringLiteral("sourcelessWindow"));
    window.resize(300, 200);
    auto *source = new SourcelessDragSource(&window);
    source->setObjectName(QStringLiteral("sourceless"));
    source->setGeometry(10, 10, 150, 150);
    window.show();
    ASSERT_TRUE(QTest::qWaitForWindowExposed(&window));

    QJsonObject args = centerOf(source);
    args.insert(QStringLiteral("toX"), 250);
    args.insert(QStringLiteral("toY"), 150);
    args.insert(QStringLiteral("steps"), 4);
    const QJsonObject r = call(QStringLiteral("input_drag"), args);
    const QString text = resultText(r);
    EXPECT_TRUE(text.contains(QStringLiteral("\nNo drag started: the application made a QDrag "
                                             "with no source (no parent) 4 time(s), and Qt "
                                             "ignores such a drag.")))
            << text.toStdString();
    const QJsonObject drag = dragFields(r);
    EXPECT_FALSE(drag.value(QStringLiteral("started")).toBool());
    EXPECT_EQ(drag.value(QStringLiteral("sourceless")).toInt(), 4);
}

namespace {

/// @brief A widget that starts a drag past the drag distance with
///        QApplication::activeWindow() as its parent, as KDE's item views do (design 0141).
class ActiveWindowDragSource : public QWidget
{
public:
    using QWidget::QWidget;

    int started = 0; ///< Drags made with a parent.
    int sourceless = 0; ///< Drags made with none, which Qt ignores.

protected:
    /// @brief Takes the press.
    void mousePressEvent(QMouseEvent *e) override
    {
        e->accept();
        m_pressedAt = e->position();
        m_dragging = false;
    }
    /// @brief Starts the drag, once per press.
    void mouseMoveEvent(QMouseEvent *e) override
    {
        if (m_dragging
            || (e->position() - m_pressedAt).manhattanLength() < QApplication::startDragDistance())
            return;
        QWidget *const parent = QApplication::activeWindow();
        ++(parent ? started : sourceless);
        m_dragging = parent != nullptr;
        auto *drag = new QDrag(parent);
        auto *mime = new QMimeData;
        mime->setText(QStringLiteral("dragged"));
        drag->setMimeData(mime);
        drag->exec(Qt::CopyAction);
    }

private:
    QPointF m_pressedAt; ///< Where the button went down.
    bool m_dragging = false; ///< Whether this press started a drag.
};

/// @brief A window with an ActiveWindowDragSource, shown and then put in the background.
struct BackgroundDragWindow
{
    QWidget window; ///< The window.
    ActiveWindowDragSource *source = nullptr; ///< The widget that starts the drag.
};

/// @brief input_drag's arguments from the centre of @p source to the far corner.
QJsonObject backgroundDragArgs(const QWidget *source)
{
    QJsonObject args = centerOf(source);
    args.insert(QStringLiteral("toX"), 250);
    args.insert(QStringLiteral("toY"), 150);
    args.insert(QStringLiteral("steps"), 4);
    return args;
}

} // namespace

// Design 0141: from the background, input_drag makes its window active inside Qt for the
// call, so a QDrag parented to QApplication::activeWindow() has a source and starts.
TEST_F(GuiTest, DragFromTheBackgroundActsInsideQt)
{
    BackgroundDragWindow bg;
    bg.window.setObjectName(QStringLiteral("backgroundDragWindow"));
    bg.window.resize(300, 200);
    bg.source = new ActiveWindowDragSource(&bg.window);
    bg.source->setGeometry(10, 10, 150, 150);
    bg.window.show();
    ASSERT_TRUE(QTest::qWaitForWindowExposed(&bg.window));
    putInBackground();

    QJsonObject r = call(QStringLiteral("input_drag"), backgroundDragArgs(bg.source));
    QString t = resultText(r);
    EXPECT_EQ(bg.source->started, 1) << t.toStdString();
    EXPECT_EQ(bg.source->sourceless, 0) << t.toStdString();
    EXPECT_TRUE(dragFields(r).value(QStringLiteral("started")).toBool()) << t.toStdString();
    EXPECT_EQ(QGuiApplication::focusWindow(), nullptr);
    EXPECT_TRUE(t.contains(QStringLiteral("Note: the application is in the background, so "
                                          "Sonde made")))
            << t.toStdString();
    EXPECT_TRUE(t.contains(QStringLiteral("Qt acted as for an active window"))) << t.toStdString();
    const QJsonObject structured = r.value(QStringLiteral("structuredContent")).toObject();
    EXPECT_EQ(structured.value(QStringLiteral("activatedInQt")), QJsonValue(true));
    EXPECT_EQ(structured.value(QStringLiteral("windowActive")), QJsonValue(false));

    // The note is short the second time.
    r = call(QStringLiteral("input_drag"), backgroundDragArgs(bg.source));
    t = resultText(r);
    EXPECT_EQ(bg.source->started, 2) << t.toStdString();
    EXPECT_TRUE(t.contains(QStringLiteral("\n(Active inside Qt for this call.)")))
            << t.toStdString();
    EXPECT_FALSE(t.contains(QStringLiteral("Note:"))) << t.toStdString();
    EXPECT_EQ(QGuiApplication::focusWindow(), nullptr);
}

// Design 0143: a widget window whose transient Qt Quick window has the focus says it is
// active, but QApplication::activeWindow() is null; input_drag activates it first, so its
// QDrag has a source.
TEST_F(GuiTest, DragActivatesAWindowWhoseTransientChildHasTheFocus)
{
#if defined(Q_OS_WIN)
    if (QGuiApplication::platformName() == QLatin1StringView("minimal"))
        GTEST_SKIP() << "minimal's dispatcher on Windows never delivers the focus change "
                        "requestActivate() queues";
#endif
    BackgroundDragWindow bg;
    bg.window.setObjectName(QStringLiteral("backgroundDragWindow"));
    bg.window.resize(300, 200);
    bg.source = new ActiveWindowDragSource(&bg.window);
    bg.source->setGeometry(10, 10, 150, 150);
    bg.window.show();
    ASSERT_TRUE(QTest::qWaitForWindowExposed(&bg.window));
    QQuickWindow child;
    child.setTitle(QStringLiteral("Tools"));
    child.setTransientParent(bg.window.windowHandle());
    child.resize(120, 80);
    child.show();
    child.requestActivate();
    // Not qWaitForWindowActive(): a transient window is active as soon as its parent is.
    ASSERT_TRUE(QTest::qWaitFor([&] { return QGuiApplication::focusWindow() == &child; }, 2000));
    ASSERT_TRUE(bg.window.windowHandle()->isActive());

    const QJsonObject r = call(QStringLiteral("input_drag"), backgroundDragArgs(bg.source));
    const QString t = resultText(r);
    EXPECT_EQ(bg.source->started, 1) << t.toStdString();
    EXPECT_EQ(bg.source->sourceless, 0) << t.toStdString();
    EXPECT_TRUE(t.contains(QStringLiteral(": the focus was in its ") + ObjectTree::idFor(&child)))
            << t.toStdString();
}

// Design 0141: with activation turned off, the drag is sourceless as before, and the reply
// names the switch.
TEST_F(GuiTest, DragFromTheBackgroundNamesTheSwitchWhenOff)
{
    const ScopedEnv off("SONDE_ACTIVATE_INSIDE_QT", "0");
    BackgroundDragWindow bg;
    bg.window.setObjectName(QStringLiteral("backgroundDragWindow"));
    bg.window.resize(300, 200);
    bg.source = new ActiveWindowDragSource(&bg.window);
    bg.source->setGeometry(10, 10, 150, 150);
    bg.window.show();
    ASSERT_TRUE(QTest::qWaitForWindowExposed(&bg.window));
    putInBackground();

    const QJsonObject r = call(QStringLiteral("input_drag"), backgroundDragArgs(bg.source));
    const QString t = resultText(r);
    EXPECT_EQ(bg.source->started, 0) << t.toStdString();
    EXPECT_GT(bg.source->sourceless, 0) << t.toStdString();
    EXPECT_TRUE(t.contains(QStringLiteral("\nNo drag started: the application made a QDrag "
                                          "with no source")))
            << t.toStdString();
    EXPECT_TRUE(t.contains(QStringLiteral("is off (SONDE_ACTIVATE_INSIDE_QT=0).")))
            << t.toStdString();
    EXPECT_FALSE(r.value(QStringLiteral("structuredContent"))
                         .toObject()
                         .contains(QStringLiteral("activatedInQt")));
}

// Design 0140: when Sonde's events met every need, the reply says so: the choice was the
// application's.
TEST_F(GuiTest, NoDragSaysEveryNeedWasMet)
{
    const QJsonObject r = call(QStringLiteral("input_drag"),
                               { { QStringLiteral("object"), QStringLiteral("slider") },
                                 { QStringLiteral("toObject"), QStringLiteral("button") } });
    const QString text = resultText(r);
    EXPECT_TRUE(text.contains(QStringLiteral("\nNo QDrag started, though the press and 10 move(s) "
                                             "with the button held reached ")))
            << text.toStdString();
    EXPECT_TRUE(text.contains(QStringLiteral("QSlider#slider, up to "))) << text.toStdString();
    EXPECT_TRUE(text.contains(QStringLiteral(": whether to start one was the application's "
                                             "choice.")))
            << text.toStdString();
    const QJsonObject drag = dragFields(r);
    EXPECT_EQ(drag.value(QStringLiteral("pressTakenBy")).toString(), ObjectTree::idFor(slider));
    EXPECT_EQ(drag.value(QStringLiteral("movesTo")).toString(), ObjectTree::idFor(slider));
    EXPECT_GE(drag.value(QStringLiteral("distance")).toInt(),
              drag.value(QStringLiteral("dragDistance")).toInt());
}

// The review of 1.15.0: input the platform queues while input_scroll runs, such as the
// user's, is delivered as the user's, not inside the mark that keeps Sonde's own out of
// recordings.
TEST_F(GuiTest, InputQueuedBeforeAScrollIsNotMarkedAsSondes)
{
#if defined(Q_OS_WIN)
    GTEST_SKIP() << "queues the user's wheel through a symbol looked up by its Itanium name";
#else
    using HandleWheel = void (*)(QWindow *, const QPointF &, const QPointF &, QPoint, QPoint,
                                 Qt::KeyboardModifiers, Qt::ScrollPhase);
    const auto queueWheel = reinterpret_cast<HandleWheel>(
            dlsym(RTLD_DEFAULT,
                  "_Z19qt_handleWheelEventP7QWindowRK7QPointFS3_6QPointS4_"
                  "6QFlagsIN2Qt16KeyboardModifierEENS6_11ScrollPhaseE"));
    if (!queueWheel)
        GTEST_SKIP() << "this Qt doesn't export qt_handleWheelEvent";
    QWindow *window = form->windowHandle();
    ASSERT_TRUE(window);
    // Whether each wheel event the window gets is marked as Sonde's, in order. The user's
    // wheel is queued as a platform queues it, while the tool runs: during the move it sends
    // before the wheel.
    QList<bool> marked;
    struct Watch : QObject
    {
        QList<bool> *marked = nullptr;
        HandleWheel queueWheel = nullptr;
        bool queued = false;
        bool eventFilter(QObject *o, QEvent *e) override
        {
            auto *w = qobject_cast<QWindow *>(o);
            if (e->type() == QEvent::MouseMove && w && !queued) {
                queued = true;
                const QPointF at(5, 5);
                queueWheel(w, at, w->mapToGlobal(at), QPoint(), QPoint(0, -120), Qt::NoModifier,
                           Qt::NoScrollPhase);
            } else if (e->type() == QEvent::Wheel) {
                marked->append(Sonde::Input::Injecting::active());
            }
            return QObject::eventFilter(o, e);
        }
    } watch;
    watch.marked = &marked;
    watch.queueWheel = queueWheel;
    window->installEventFilter(&watch);
    (void)text(QStringLiteral("input_scroll"),
               { { QStringLiteral("object"), QStringLiteral("list") },
                 { QStringLiteral("deltaY"), 1 } });
    window->removeEventFilter(&watch);
    EXPECT_TRUE(watch.queued);
    EXPECT_EQ(marked, QList<bool>({ false, true }));
#endif
}

// The review of 1.15.0: a window-modal dialog blocks its window's siblings too, as Qt
// documents, and the reply says so.
TEST_F(GuiTest, AWindowModalDialogsNoteCoversItsWindowsSiblings)
{
    QWidget with(form.get(), Qt::Window);
    with.setWindowTitle(QStringLiteral("With Dialog"));
    with.resize(200, 100);
    QWidget sibling(form.get(), Qt::Window);
    sibling.setWindowTitle(QStringLiteral("Sibling"));
    sibling.resize(200, 100);
    auto *press = new QPushButton(QStringLiteral("Press"), &sibling);
    press->setObjectName(QStringLiteral("siblingButton"));
    int pressed = 0;
    QObject::connect(press, &QPushButton::clicked, [&] { ++pressed; });
    with.show();
    sibling.show();
    ASSERT_TRUE(QTest::qWaitForWindowExposed(&sibling));
    QDialog dialog(&with);
    dialog.setWindowTitle(QStringLiteral("Hold on"));
    dialog.setWindowModality(Qt::WindowModal);
    dialog.show();
    ASSERT_TRUE(QTest::qWaitForWindowExposed(&dialog));
    const QString t = text(QStringLiteral("input_click"),
                           { { QStringLiteral("object"), QStringLiteral("siblingButton") } });
    EXPECT_EQ(pressed, 0) << "Qt let the click through: the test's premise is wrong";
    EXPECT_TRUE(t.contains(QStringLiteral("is modal"))) << t.toStdString();
    EXPECT_TRUE(t.contains(QStringLiteral("Hold on"))) << t.toStdString();
}

// Design 0193: app_info names a modal window while one is open, with its modality, and
// nothing once it closes.
TEST_F(GuiTest, AppInfoNamesAModalWindowWhileOneIsOpen)
{
    const auto modalNow = [this] {
        return call(QStringLiteral("app_info"))
                .value(QStringLiteral("structuredContent"))
                .toObject()
                .value(QStringLiteral("modalWindow"));
    };
    EXPECT_TRUE(modalNow().isUndefined());

    QDialog save(form.get());
    save.setWindowTitle(QStringLiteral("Save Document"));
    save.setWindowModality(Qt::ApplicationModal);
    save.show();
    ASSERT_TRUE(QTest::qWaitForWindowExposed(&save));
    const QJsonObject shown = modalNow().toObject();
    EXPECT_EQ(shown.value(QStringLiteral("window")).toString(),
              ObjectTree::idFor(Gui::objectForWindow(save.windowHandle())));
    EXPECT_EQ(shown.value(QStringLiteral("title")).toString(), QStringLiteral("Save Document"));
    EXPECT_EQ(shown.value(QStringLiteral("modality")).toString(),
              QStringLiteral("ApplicationModal"));
    save.close();
    ASSERT_TRUE(waitUntil([&] { return !save.isVisible(); }));
    EXPECT_TRUE(modalNow().isUndefined());

    QDialog hold(form.get());
    hold.setWindowTitle(QStringLiteral("Hold on"));
    hold.setWindowModality(Qt::WindowModal);
    hold.show();
    ASSERT_TRUE(QTest::qWaitForWindowExposed(&hold));
    EXPECT_EQ(modalNow().toObject().value(QStringLiteral("modality")).toString(),
              QStringLiteral("WindowModal"));
}

// Design 0092: input_scroll goes through Qt's input path, so a window behind a modal dialog
// doesn't scroll, and the reply says which window holds the input, as a click's does.
TEST_F(GuiTest, AWindowBehindAModalDialogDoesNotScroll)
{
    QScrollBar *bar = list->verticalScrollBar();
    bar->setValue(0);
    QDialog dialog(form.get());
    dialog.setWindowTitle(QStringLiteral("Hold on"));
    dialog.setWindowModality(Qt::ApplicationModal);
    dialog.show();
    ASSERT_TRUE(QTest::qWaitForWindowExposed(&dialog));
    const QJsonObject args{ { QStringLiteral("object"), QStringLiteral("list") },
                            { QStringLiteral("deltaY"), 3 } };
    const QString scrolled = text(QStringLiteral("input_scroll"), args);
    EXPECT_EQ(bar->value(), 0) << scrolled.toStdString();
    EXPECT_TRUE(scrolled.contains(QStringLiteral("is modal"))) << scrolled.toStdString();
    EXPECT_TRUE(scrolled.contains(QStringLiteral("Hold on"))) << scrolled.toStdString();
    const QString clicked = text(QStringLiteral("input_click"),
                                 { { QStringLiteral("object"), QStringLiteral("check") } });
    EXPECT_TRUE(clicked.contains(QStringLiteral("is modal"))) << clicked.toStdString();

    // Once it closes, the same scroll moves the list.
    dialog.close();
    (void)text(QStringLiteral("input_scroll"), args);
    EXPECT_GT(bar->value(), 0);
}

// Design 0092: a dialog the click opens with open() (window-modal, no nested loop) is named
// in the reply too.
TEST_F(GuiTest, AClickThatOpensADialogWithOpenNamesIt)
{
    QDialog dialog(form.get());
    dialog.setWindowTitle(QStringLiteral("Discard draft?"));
    const QMetaObject::Connection opens =
            QObject::connect(button, &QPushButton::clicked, &dialog, &QDialog::open);
    const QJsonObject r = call(QStringLiteral("input_click"),
                               { { QStringLiteral("object"), QStringLiteral("button") } });
    QObject::disconnect(opens);
    const QString said = resultText(r);
    EXPECT_TRUE(said.contains(QStringLiteral("A modal window opened"))) << said.toStdString();
    EXPECT_EQ(r.value(QStringLiteral("structuredContent"))
                      .toObject()
                      .value(QStringLiteral("waiting"))
                      .toObject()
                      .value(QStringLiteral("title"))
                      .toString(),
              QStringLiteral("Discard draft?"));
    dialog.reject();

    // A click that opens nothing says nothing of the kind.
    const QString plain = text(QStringLiteral("input_click"),
                               { { QStringLiteral("object"), QStringLiteral("check") } });
    EXPECT_FALSE(plain.contains(QStringLiteral("modal"))) << plain.toStdString();
}

TEST_F(GuiTest, InspectingATabBarGivesWhereEachTabIs)
{
    // Tabs aren't objects: object_inspect says where each is, in the coordinates the
    // input tools take, and a click there reaches the tab (design 0099).
    auto *bar = new QTabBar(form.get());
    bar->setObjectName(QStringLiteral("tabs"));
    bar->addTab(QStringLiteral("Home"));
    bar->addTab(QStringLiteral("tmp"));
    bar->addTab(QStringLiteral("usr"));
    bar->move(0, form->height() - 40);
    bar->resize(bar->sizeHint());
    bar->show();
    bar->raise();
    const QString t = text(QStringLiteral("object_inspect"),
                           { { QStringLiteral("object"), QStringLiteral("tabs") } });
    const QPoint centre = bar->mapTo(form.get(), bar->tabRect(2).center());
    EXPECT_TRUE(t.contains(QStringLiteral("tabs (window coordinates): 3"))) << t.toStdString();
    EXPECT_TRUE(t.contains(
            QStringLiteral("tab 2: \"usr\", centre (%1, %2)").arg(centre.x()).arg(centre.y())))
            << t.toStdString();
    EXPECT_TRUE(t.contains(QStringLiteral("tab 0: \"Home\""))
                && t.contains(QStringLiteral(", current")))
            << t.toStdString();
    text(QStringLiteral("input_click"),
         { { QStringLiteral("window"), QStringLiteral("form") },
           { QStringLiteral("x"), centre.x() },
           { QStringLiteral("y"), centre.y() },
           { QStringLiteral("settleMs"), 0 } });
    EXPECT_EQ(bar->currentIndex(), 2);
    delete bar;
}

TEST_F(GuiTest, ScrollSaysWhatScrolled)
{
    // What the wheel moved, or that nothing did: Qt doesn't say whether anything accepted
    // the event, but the scroll bars do (design 0099).
    list->scrollToTop();
    const QScrollBar *bar = list->verticalScrollBar();
    ASSERT_EQ(bar->value(), 0);
    QJsonObject r = call(QStringLiteral("input_scroll"),
                         { { QStringLiteral("object"), QStringLiteral("list") },
                           { QStringLiteral("deltaY"), -1 },
                           { QStringLiteral("settleMs"), 0 } });
    QString t = resultText(r);
    EXPECT_EQ(bar->value(), 0) << t.toStdString();
    EXPECT_TRUE(t.contains(QStringLiteral("Nothing scrolled"))) << t.toStdString();
    EXPECT_TRUE(r.value(QStringLiteral("structuredContent"))
                        .toObject()
                        .value(QStringLiteral("scrolled"))
                        .toArray()
                        .isEmpty());

    r = call(QStringLiteral("input_scroll"),
             { { QStringLiteral("object"), QStringLiteral("list") },
               { QStringLiteral("deltaY"), 1 },
               { QStringLiteral("settleMs"), 0 } });
    t = resultText(r);
    ASSERT_GT(bar->value(), 0) << t.toStdString();
    EXPECT_TRUE(t.contains(QStringLiteral("Scrolled:\n  ") + ObjectTree::describeBrief(bar)
                           + QStringLiteral(" in ") + ObjectTree::describeBrief(list)
                           + QStringLiteral(": value 0 -> %1").arg(bar->value())))
            << t.toStdString();
    const QJsonArray scrolled = r.value(QStringLiteral("structuredContent"))
                                        .toObject()
                                        .value(QStringLiteral("scrolled"))
                                        .toArray();
    ASSERT_EQ(scrolled.size(), 1);
    EXPECT_EQ(scrolled.at(0).toObject().value(QStringLiteral("object")).toString(),
              ObjectTree::idFor(bar));
    EXPECT_EQ(scrolled.at(0).toObject().value(QStringLiteral("to")).toInt(), bar->value());
}

TEST_F(GuiTest, ObjectAtPassesOverTheOverlayOfAPopupElsewhere)
{
    // A toast is a popup in Qt Quick Controls' overlay, which covers the window: where the
    // toast isn't, a click reaches what is below, and object_at says so; a modal popup's
    // overlay does take it.
    QQmlComponent component(&engine);
    component.setData(R"(
        import QtQuick
        import QtQuick.Controls
        ApplicationWindow {
            title: "Toast Window"
            width: 300; height: 200; visible: true
            Button { objectName: "underToast"; x: 20; y: 20; width: 100; height: 40 }
            Popup { objectName: "toast"; x: 150; y: 140; width: 120; height: 40; visible: true }
            Popup { objectName: "dialog"; modal: true; dim: false; x: 150; y: 20; width: 60; height: 40 }
        }
    )",
                      QUrl());
    const std::unique_ptr<QObject> window(component.create());
    ASSERT_TRUE(window) << component.errorString().toStdString();
    ASSERT_TRUE(QTest::qWaitForWindowExposed(qobject_cast<QWindow *>(window.get())));
    const QObject *underToast = window->findChild<QObject *>(QStringLiteral("underToast"));
    ASSERT_NE(underToast, nullptr);
    const auto at = [this] {
        return text(QStringLiteral("object_at"),
                    { { QStringLiteral("window"), QStringLiteral("Toast Window") },
                      { QStringLiteral("x"), 70 },
                      { QStringLiteral("y"), 40 } });
    };
    QString t = at();
    EXPECT_FALSE(t.contains(QStringLiteral("QQuickOverlay"))) << t.toStdString();
    EXPECT_TRUE(t.contains(ObjectTree::describeBrief(underToast))) << t.toStdString();

    auto *dialog = window->findChild<QObject *>(QStringLiteral("dialog"));
    ASSERT_NE(dialog, nullptr);
    dialog->setProperty("visible", true);
    ASSERT_TRUE(QTest::qWaitFor([dialog] { return dialog->property("opened").toBool(); }));
    t = at();
    EXPECT_TRUE(t.contains(QStringLiteral("QQuickOverlay"))) << t.toStdString();
    dialog->setProperty("visible", false);
    ASSERT_TRUE(QTest::qWaitFor([dialog] { return !dialog->property("visible").toBool(); }));
    t = at();
    ASSERT_FALSE(t.contains(QStringLiteral("QQuickOverlay"))) << t.toStdString();

    // A modal popup made with no QObject parent, shown in the overlay, takes it too.
    QQmlComponent loose(&engine);
    loose.setData(R"(
        import QtQuick
        import QtQuick.Controls
        Popup { objectName: "loose"; modal: true; dim: false; x: 150; y: 20; width: 60; height: 40 }
    )",
                  QUrl());
    std::unique_ptr<QObject> popup(loose.beginCreate(engine.rootContext()));
    ASSERT_TRUE(popup) << loose.errorString().toStdString();
    ASSERT_EQ(popup->parent(), nullptr);
    popup->setProperty(
            "parent",
            QVariant::fromValue(qobject_cast<QQuickWindow *>(window.get())->contentItem()));
    loose.completeCreate();
    popup->setProperty("visible", true);
    ASSERT_TRUE(QTest::qWaitFor([&popup] { return popup->property("opened").toBool(); }));
    t = at();
    EXPECT_TRUE(t.contains(QStringLiteral("QQuickOverlay"))) << t.toStdString();
}

TEST_F(GuiTest, InspectingAHeaderGivesWhereEachSectionIs)
{
    // Header sections aren't objects either: object_inspect lists them in the order shown,
    // and a click at a section's centre sorts by it.
    QStandardItemModel model(3, 3);
    model.setHorizontalHeaderLabels(
            { QStringLiteral("Name"), QStringLiteral("Size"), QStringLiteral("Date") });
    for (int row = 0; row < 3; ++row)
        model.setItem(row, 1, new QStandardItem(QString::number(3 - row)));
    auto *view = new QTableView(form.get());
    view->setObjectName(QStringLiteral("sortable"));
    view->setModel(&model);
    view->setSortingEnabled(true);
    view->sortByColumn(0, Qt::AscendingOrder);
    view->horizontalHeader()->moveSection(2, 0); // Date shown first
    view->setGeometry(0, 0, 300, 150);
    view->show();
    view->raise();
    const QHeaderView *header = view->horizontalHeader();
    const QString t = text(QStringLiteral("object_inspect"),
                           { { QStringLiteral("object"), ObjectTree::idFor(header) } });
    EXPECT_TRUE(t.contains(QStringLiteral("sections (in the order shown, window coordinates): 3")))
            << t.toStdString();
    EXPECT_TRUE(t.contains(QStringLiteral("section 0 (column 2): \"Date\""))) << t.toStdString();
    EXPECT_TRUE(t.contains(QStringLiteral("(column 0): \"Name\""))
                && t.contains(QStringLiteral(", sorted ascending")))
            << t.toStdString();

    const QRect r(header->sectionViewportPosition(1), 0, header->sectionSize(1),
                  header->viewport()->height());
    const QPoint centre = header->viewport()->mapTo(form.get(), r.center());
    EXPECT_TRUE(t.contains(QStringLiteral("section 2 (column 1): \"Size\", centre (%1, %2)")
                                   .arg(centre.x())
                                   .arg(centre.y())))
            << t.toStdString();
    text(QStringLiteral("input_click"),
         { { QStringLiteral("window"), QStringLiteral("form") },
           { QStringLiteral("x"), centre.x() },
           { QStringLiteral("y"), centre.y() },
           { QStringLiteral("settleMs"), 0 } });
    EXPECT_EQ(header->sortIndicatorSection(), 1);
    delete view;
}
