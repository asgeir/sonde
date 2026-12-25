// Recording a person's input (design 0035, phase 2): sonde/recordStart and sonde/recordStop.
//
// The person is played by Qt's own input entry points, called directly: to Qt that is the
// same as a real mouse and keyboard. The input tools' events, which go through the same
// entry points, must be left out of the recording.

#include "guifixture.h"
#include "person.h"

#include <QtCore/QJsonArray>
#include <QtCore/QPointer>
#include <QtGui/QAction>
#include <QtQml/QQmlComponent>
#include <QtQuick/QQuickItem>
#include <QtQuick/QQuickWindow>
#include <QtWidgets/QMenu>
#include <QtWidgets/QLabel>
#include <QtWidgets/QMenuBar>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QSpinBox>

#include <memory>

using namespace SondeTest;

namespace {

/// @brief A recording's steps, as "call args" lines, for comparing.
QStringList lines(const QJsonObject &recording)
{
    QStringList out;
    for (const auto &s : recording.value(QStringLiteral("steps")).toArray()) {
        const QJsonObject step = s.toObject();
        out << step.value(QStringLiteral("call")).toString() + u' '
                        + QString::fromUtf8(
                                QJsonDocument(step.value(QStringLiteral("args")).toObject())
                                        .toJson(QJsonDocument::Compact));
    }
    return out;
}

} // namespace

/// @brief The widget-only fixture with a recording client.
class RecordingTest : public GuiTest
{
protected:
    bool withQuick() const override { return false; }

    /// @brief Starts recording.
    void start()
    {
        const QJsonObject r = client->request(QStringLiteral("sonde/recordStart"));
        ASSERT_TRUE(r.contains(QStringLiteral("result")))
                << QJsonDocument(r).toJson().toStdString();
    }
    /// @brief Stops recording, and returns the recording.
    QJsonObject stop()
    {
        return client->request(QStringLiteral("sonde/recordStop"))
                .value(QStringLiteral("result"))
                .toObject();
    }
    Person person; ///< At the keyboard.
};

TEST_F(RecordingTest, ClicksAndTypingBecomeSteps)
{
    start();
    person.click(edit);
    person.type(edit, QStringLiteral("SAVE10"));
    person.click(button);
    const QStringList steps = lines(stop());
    EXPECT_EQ(steps,
              (QStringList{ R"(input_click {"object":"#edit"})",
                            R"(input_text {"object":"#edit","text":"SAVE10"})",
                            R"(input_click {"object":"#button"})" }))
            << steps.join(u'\n').toStdString();
    EXPECT_EQ(buttonClicks, 1);
}

TEST_F(RecordingTest, TheToolsInputIsLeftOut)
{
    start();
    call(QStringLiteral("input_click"), { { QStringLiteral("object"), QStringLiteral("button") } });
    call(QStringLiteral("input_text"),
         { { QStringLiteral("object"), QStringLiteral("edit") },
           { QStringLiteral("text"), QStringLiteral("x") } });
    person.click(button);
    EXPECT_EQ(lines(stop()), QStringList{ R"(input_click {"object":"#button"})" });
    EXPECT_EQ(buttonClicks, 2);
}

TEST_F(RecordingTest, KeysAndShortcutsAreInputKeys)
{
    start();
    person.click(edit);
    person.press(edit, Qt::Key_Return);
    person.press(edit, Qt::Key_A, Qt::ControlModifier);
    const QStringList steps = lines(stop());
    ASSERT_EQ(steps.size(), 3) << steps.join(u'\n').toStdString();
    EXPECT_EQ(steps.at(1), R"(input_keys {"keys":"Return","object":"#edit"})");
    EXPECT_EQ(steps.at(2), R"(input_keys {"keys":"Ctrl+A","object":"#edit"})");
}

TEST_F(RecordingTest, APasswordIsNeverRecorded)
{
    edit->setEchoMode(QLineEdit::Password);
    start();
    person.click(edit);
    person.type(edit, QStringLiteral("hunter2"));
    person.click(button);
    const QJsonObject recording = stop();
    const QByteArray all = QJsonDocument(recording).toJson();
    EXPECT_FALSE(all.contains("hunter2"));
    EXPECT_EQ(recording.value(QStringLiteral("secrets")).toArray(),
              QJsonArray{ QStringLiteral("#edit") });
    const QJsonObject typed = recording.value(QStringLiteral("steps")).toArray().at(1).toObject();
    EXPECT_EQ(typed.value(QStringLiteral("secret")).toInt(-1), 0);
}

TEST_F(RecordingTest, APasswordCharacterTypedWithAltGrOrOptionIsNeverRecorded)
{
    edit->setEchoMode(QLineEdit::Password);
    start();
    person.click(edit);
    person.type(edit, QStringLiteral("hun"));
    person.typeWith(edit, u'@', Qt::ControlModifier | Qt::AltModifier); // AltGr on Windows
    person.typeWith(edit, u'\u00e6', Qt::AltModifier); // Option on macOS
    person.type(edit, QStringLiteral("ter2"));
    person.click(button);
    const QJsonObject recording = stop();
    const QJsonArray steps = recording.value(QStringLiteral("steps")).toArray();
    ASSERT_EQ(steps.size(), 3) << QJsonDocument(recording).toJson().toStdString();
    EXPECT_EQ(steps.at(1).toObject().value(QStringLiteral("secret")).toInt(-1), 0);
    const QString all = QString::fromUtf8(QJsonDocument(recording).toJson());
    EXPECT_FALSE(all.contains(u'@') || all.contains(u'\u00e6')) << all.toStdString();
}

TEST_F(RecordingTest, AShortcutInAPasswordFieldIsAStep)
{
    // Command+V on macOS (Qt's Control) may come with the letter as its text: still a
    // shortcut, not a character of the password.
    edit->setEchoMode(QLineEdit::Password);
    start();
    person.click(edit);
    person.type(edit, QStringLiteral("hunter2"));
    person.typeWith(edit, u'a', Qt::ControlModifier);
    person.click(button);
    const QJsonObject recording = stop();
    const QJsonArray steps = recording.value(QStringLiteral("steps")).toArray();
    ASSERT_EQ(steps.size(), 4) << QJsonDocument(recording).toJson().toStdString();
    EXPECT_EQ(steps.at(1).toObject().value(QStringLiteral("secret")).toInt(-1), 0);
    EXPECT_EQ(steps.at(2).toObject().value(QStringLiteral("call")).toString(),
              QStringLiteral("input_keys"))
            << QJsonDocument(recording).toJson().toStdString();
}

TEST_F(RecordingTest, AClickAwayFromTheMiddleKeepsItsPlace)
{
    start();
    person.click(slider, QPoint(slider->width() - 3, slider->height() / 2));
    const QStringList steps = lines(stop());
    ASSERT_EQ(steps.size(), 1);
    EXPECT_TRUE(steps.first().startsWith(R"(input_click {"object":"#slider","x":)"))
            << steps.first().toStdString();
}

TEST_F(RecordingTest, ACellIsClickedThroughItsView)
{
    start();
    list->scrollToTop();
    QApplication::processEvents();
    const QRect cell = list->visualItemRect(list->item(2));
    person.click(list->viewport(), cell.center());
    EXPECT_EQ(lines(stop()), QStringList{ R"(cell_click {"object":"#list","row":2})" });
}

TEST_F(RecordingTest, AMenuItemIsItsActionsTrigger)
{
    auto *bar = new QMenuBar(form.get());
    QMenu *fileMenu = bar->addMenu(QStringLiteral("&File"));
    QAction *save = fileMenu->addAction(QStringLiteral("&Save"));
    int saved = 0;
    QObject::connect(save, &QAction::triggered, [&saved] { ++saved; });
    bar->show();
    QApplication::processEvents();
    start();
    // Choosing it in the menu: a press and release on the menu, then the action fires.
    person.click(bar, bar->actionGeometry(fileMenu->menuAction()).center());
    save->trigger(); // what the menu does when its item is released on
    fileMenu->close();
    EXPECT_EQ(lines(stop()),
              QStringList{ R"(object_invoke {"method":"trigger","object":"QAction[text=Save]"})" });
    EXPECT_EQ(saved, 1);
}

TEST_F(RecordingTest, AMenuBuiltWhenItOpensIsHeardToo)
{
    // Its items are made in aboutToShow, after recording started.
    auto *bar = new QMenuBar(form.get());
    QMenu *recent = bar->addMenu(QStringLiteral("&Recent"));
    QAction *notes = nullptr;
    QObject::connect(recent, &QMenu::aboutToShow, [recent, &notes] {
        recent->clear();
        notes = recent->addAction(QStringLiteral("notes.txt"));
        recent->addAction(QStringLiteral("todo.txt"));
    });
    bar->show();
    QApplication::processEvents();
    start();
    person.click(bar, bar->actionGeometry(recent->menuAction()).center());
    ASSERT_NE(notes, nullptr) << "the menu didn't open";
    notes->trigger(); // what the menu does when its item is released on
    recent->close();
    EXPECT_EQ(lines(stop()),
              QStringList{
                      R"(object_invoke {"method":"trigger","object":"QAction[text=notes.txt]"})" });
}

TEST_F(RecordingTest, AnActionFoundTwiceIsRecordedOnce)
{
    // On a menu and a tool bar: one action, found twice when recording starts, and added
    // again while it records.
    auto *bar = new QMenuBar(form.get());
    QMenu *fileMenu = bar->addMenu(QStringLiteral("&File"));
    QAction *save = fileMenu->addAction(QStringLiteral("&Save"));
    form->addAction(save);
    bar->show();
    QApplication::processEvents();
    start();
    bar->addAction(save);
    person.click(bar, bar->actionGeometry(fileMenu->menuAction()).center());
    save->trigger();
    fileMenu->close();
    EXPECT_EQ(lines(stop()),
              QStringList{ R"(object_invoke {"method":"trigger","object":"QAction[text=Save]"})" });
}

TEST_F(RecordingTest, ANewObjectIsWaitedForAndAPauseNoted)
{
    hiddenLabel->hide();
    auto *late = new QPushButton(QStringLiteral("Later"), form.get());
    late->setObjectName(QStringLiteral("late"));
    late->hide();
    QObject::connect(button, &QPushButton::clicked, late,
                     [late] { QTimer::singleShot(50, late, [late] { late->show(); }); });
    start();
    person.click(button);
    QTest::qWait(1100);
    person.click(late);
    const QJsonArray steps = stop().value(QStringLiteral("steps")).toArray();
    ASSERT_EQ(steps.size(), 2);
    const QJsonObject second = steps.at(1).toObject();
    EXPECT_EQ(second.value(QStringLiteral("waitFor")).toString(), QStringLiteral("#late"));
    EXPECT_GE(second.value(QStringLiteral("pauseMs")).toInteger(), 1000);
    EXPECT_FALSE(steps.at(0).toObject().contains(QStringLiteral("waitFor")));
}

TEST_F(RecordingTest, StartingTwiceOrStoppingFirstIsRefused)
{
    EXPECT_TRUE(
            client->request(QStringLiteral("sonde/recordStop")).contains(QStringLiteral("error")));
    start();
    EXPECT_TRUE(
            client->request(QStringLiteral("sonde/recordStart")).contains(QStringLiteral("error")));
    stop();
}

TEST_F(RecordingTest, TheMethodsArentTools)
{
    const QJsonArray tools = client->request(QStringLiteral("tools/list"))
                                     .value(QStringLiteral("result"))
                                     .toObject()
                                     .value(QStringLiteral("tools"))
                                     .toArray();
    // The recorder's own methods (sonde/recordStart, sonde/recordStop) aren't offered as
    // tools; state_record, which records properties, is a tool of its own.
    for (const auto &t : tools) {
        const QString tool = t.toObject().value(QStringLiteral("name")).toString();
        EXPECT_FALSE(tool.contains(QStringLiteral("recordStart"))
                     || tool.contains(QStringLiteral("recordStop"))
                     || tool.startsWith(QStringLiteral("sonde/")))
                << tool.toStdString();
    }
}

TEST_F(RecordingTest, ADoubleClickIsOneStep)
{
    start();
    person.doubleClick(button);
    EXPECT_EQ(lines(stop()), QStringList{ R"(input_click {"count":2,"object":"#button"})" });
}

TEST_F(RecordingTest, RepeatedKeysAreOneSequence)
{
    start();
    person.click(edit);
    person.press(edit, Qt::Key_Backspace);
    person.press(edit, Qt::Key_Backspace);
    const QStringList steps = lines(stop());
    ASSERT_EQ(steps.size(), 2) << steps.join(u'\n').toStdString();
    EXPECT_EQ(steps.at(1).toStdString(),
              R"(input_keys {"keys":"Backspace, Backspace","object":"#edit"})");
}

TEST_F(RecordingTest, QtsOwnNamesArentUsed)
{
    auto *spin = new QSpinBox(form.get());
    spin->setObjectName(QStringLiteral("spin"));
    spin->setGeometry(200, 400, 80, 30);
    spin->show();
    QApplication::processEvents();
    auto *inner = spin->findChild<QLineEdit *>();
    ASSERT_TRUE(inner);
    ASSERT_EQ(inner->objectName(), QStringLiteral("qt_spinbox_lineedit"));
    start();
    person.click(inner);
    const QStringList steps = lines(stop());
    ASSERT_EQ(steps.size(), 1);
    EXPECT_TRUE(steps.first().startsWith(R"x(input_click {"object":"#spin/QLineEdit")x"))
            << steps.first().toStdString();
}

TEST_F(RecordingTest, TheStepsSoFarCanBeFetched)
{
    start();
    person.click(button);
    const QJsonObject soFar = client->request(QStringLiteral("sonde/recordSteps"))
                                      .value(QStringLiteral("result"))
                                      .toObject();
    EXPECT_EQ(lines(soFar), QStringList{ R"(input_click {"object":"#button"})" });
    person.click(edit);
    EXPECT_EQ(lines(stop()).size(), 2); // still recording after a fetch
}

// --- Show me: recording the user's turn (design 0049) --------------------------------------

TEST_F(RecordingTest, ShowMeRecordsTheUsersTurn)
{
    QString t = text(QStringLiteral("app_handover"),
                     { { QStringLiteral("to"), QStringLiteral("show") },
                       { QStringLiteral("message"), QStringLiteral("Show me the coupon") },
                       { QStringLiteral("window"), QStringLiteral("form") } });
    EXPECT_TRUE(t.contains(QStringLiteral("what they do is recorded"))) << t.toStdString();
    const QPointer<QWidget> panel =
            form->findChild<QWidget *>(QStringLiteral("sondeHandoverPanel"));
    ASSERT_TRUE(panel);
    auto *note = panel->findChild<QLabel *>(QStringLiteral("sondeHandoverRecording"));
    ASSERT_TRUE(note);
    EXPECT_TRUE(note->isVisible());

    // The user shows it, then hands control back with the panel's button: that click, and
    // their reply, aren't steps.
    person.click(edit);
    person.type(edit, QStringLiteral("SAVE10"));
    person.click(button);
    auto *handBack = panel->findChild<QPushButton *>(QStringLiteral("sondeHandoverButton"));
    ASSERT_TRUE(handBack);
    person.click(handBack);
    EXPECT_FALSE(note->isVisible());

    t = text(QStringLiteral("event_read"),
             { { QStringLiteral("sources"), QJsonArray{ QStringLiteral("handover") } } });
    EXPECT_TRUE(t.contains(QStringLiteral("and showed you 3 step(s)"))) << t.toStdString();
    EXPECT_TRUE(t.contains(QStringLiteral(R"(input_click({\"object\":\"#edit\"}))")))
            << t.toStdString();
    EXPECT_TRUE(
            t.contains(QStringLiteral(R"(input_text({\"object\":\"#edit\",\"text\":\"SAVE10\"}))")))
            << t.toStdString();
    EXPECT_TRUE(t.contains(QStringLiteral(R"(input_click({\"object\":\"#button\"}))")))
            << t.toStdString();
    EXPECT_EQ(buttonClicks, 1);
    // The recorder is free again.
    start();
    stop();
}

TEST_F(RecordingTest, ShowMeGivesACellsClickAsToolCalls)
{
    call(QStringLiteral("app_handover"),
         { { QStringLiteral("to"), QStringLiteral("show") },
           { QStringLiteral("message"), QStringLiteral("Show me the row") },
           { QStringLiteral("window"), QStringLiteral("form") } });
    const auto *panel = form->findChild<QWidget *>(QStringLiteral("sondeHandoverPanel"));
    ASSERT_TRUE(panel);
    list->scrollToTop();
    QApplication::processEvents();
    person.click(list->viewport(), list->visualItemRect(list->item(1)).center());
    auto *handBack = panel->findChild<QPushButton *>(QStringLiteral("sondeHandoverButton"));
    ASSERT_TRUE(handBack);
    person.click(handBack);

    const QString t =
            text(QStringLiteral("event_wait"),
                 { { QStringLiteral("sources"), QJsonArray{ QStringLiteral("handover") } },
                   { QStringLiteral("sinceSequence"), 0 } });
    EXPECT_TRUE(t.contains(QStringLiteral("showed you 1 step(s)"))) << t.toStdString();
    EXPECT_TRUE(t.contains(QStringLiteral(
            R"(const cell = model_locate({ object: \"#list\", row: 1 }); input_click()")))
            << t.toStdString();
    EXPECT_FALSE(t.contains(QStringLiteral("cell_click({"))) << t.toStdString();
    // In the data, the recorder's step has the calls too: no tool is called cell_click.
    EXPECT_TRUE(t.contains(QStringLiteral(
            R"("script": "{ const cell = model_locate({ object: \"#list\", row: 1 }); input_click()")))
            << t.toStdString();
}

TEST_F(RecordingTest, OneRecordingAtATime)
{
    // sonde record first: the agent can't record the user's turn.
    start();
    QJsonObject r = call(QStringLiteral("app_handover"),
                         { { QStringLiteral("to"), QStringLiteral("show") },
                           { QStringLiteral("window"), QStringLiteral("form") } });
    EXPECT_TRUE(r.value(QStringLiteral("isError")).toBool());
    EXPECT_TRUE(resultText(r).contains(QStringLiteral("sonde record is recording")))
            << resultText(r).toStdString();
    stop();

    // The user's turn first: sonde record says why it can't start.
    const QString t = text(QStringLiteral("app_handover"),
                           { { QStringLiteral("to"), QStringLiteral("show") },
                             { QStringLiteral("window"), QStringLiteral("form") } });
    ASSERT_TRUE(t.contains(QStringLiteral("recorded"))) << t.toStdString();
    r = client->request(QStringLiteral("sonde/recordStart"));
    EXPECT_TRUE(QString::fromUtf8(QJsonDocument(r).toJson())
                        .contains(QStringLiteral("The user's turn is being recorded")))
            << QJsonDocument(r).toJson().toStdString();

    // Closing the panel throws the recording away and frees the recorder. Only the agent
    // closes it, on its turn, so the user hands control back first.
    auto *handBack = form->findChild<QPushButton *>(QStringLiteral("sondeHandoverButton"));
    ASSERT_TRUE(handBack);
    person.click(handBack);
    text(QStringLiteral("app_handover"), { { QStringLiteral("to"), QStringLiteral("close") } });
    start();
    stop();
}

TEST_F(RecordingTest, HandingBackWithoutTheRecordingKeepsNothing)
{
    text(QStringLiteral("app_handover"),
         { { QStringLiteral("to"), QStringLiteral("show") },
           { QStringLiteral("window"), QStringLiteral("form") } });
    person.click(button);
    auto *without = form->findChild<QPushButton *>(QStringLiteral("sondeHandoverWithoutButton"));
    ASSERT_TRUE(without);
    ASSERT_TRUE(without->isVisible());
    person.click(without);
    const QString t =
            text(QStringLiteral("event_read"),
                 { { QStringLiteral("sources"), QJsonArray{ QStringLiteral("handover") } } });
    EXPECT_TRUE(t.contains(QStringLiteral("chose not to share what they did"))) << t.toStdString();
    EXPECT_FALSE(t.contains(QStringLiteral("input_click"))) << t.toStdString();
    EXPECT_FALSE(without->isVisible());
    start(); // the recorder is free again
    stop();
}

/// @brief A recording client, and a Qt Quick window with a slider and a button.
class QuickRecordingTest : public RecordingTest
{
protected:
    bool withQuick() const override { return true; }

    /// @brief Opens the window.
    void SetUp() override
    {
        RecordingTest::SetUp();
        QQmlComponent component(&engine);
        component.setData("import QtQuick\nimport QtQuick.Controls.Fusion\n"
                          "Window { width: 300; height: 200; visible: true; title: 'Quick'\n"
                          "Slider { objectName: 'level'; width: 200; height: 40; to: 100 }\n"
                          "Button { objectName: 'reset'; y: 100; width: 120; height: 40\n"
                          "text: 'Reset' }\n"
                          "ItemDelegate { objectName: 'row'; y: 150; width: 280; height: 40\n"
                          "contentItem: Row { TextField { objectName: 'amount'; width: 200 } } } }",
                          QUrl());
        made.reset(component.create());
        shown = qobject_cast<QQuickWindow *>(made.get());
        ASSERT_NE(shown, nullptr) << component.errorString().toStdString();
        ASSERT_TRUE(QTest::qWaitForWindowExposed(shown));
    }
    /// @brief Closes the window before the application's.
    void TearDown() override
    {
        made.reset();
        RecordingTest::TearDown();
    }
    std::unique_ptr<QObject> made; ///< The window's owner.
    QQuickWindow *shown = nullptr; ///< The window.
};

// The slider's handle moves with the mouse: the drag starts where it was when it was pressed.
TEST_F(QuickRecordingTest, ADragStartsWhereTheHandleWas)
{
    const auto *level = shown->findChild<QQuickItem *>(QStringLiteral("level"));
    ASSERT_NE(level, nullptr);
    const auto *handle = level->property("handle").value<QQuickItem *>();
    ASSERT_NE(handle, nullptr);
    const QPointF from = handle->mapToScene(QPointF(handle->width() / 2, handle->height() / 2));
    start();
    person.drag(shown, from, from + QPointF(80, 0));
    EXPECT_GT(level->property("value").toDouble(), 30);
    const QJsonObject recording = stop();
    const QJsonArray steps = recording.value(QStringLiteral("steps")).toArray();
    ASSERT_EQ(steps.size(), 1) << lines(recording).join(u'\n').toStdString();
    const QJsonObject args = steps.first().toObject().value(QStringLiteral("args")).toObject();
    // From the handle's own corner, wherever the handle is by then.
    EXPECT_GE(args.value(QStringLiteral("x")).toInt(0), 0)
            << lines(recording).join(u'\n').toStdString();
    EXPECT_EQ(args.value(QStringLiteral("toX")).toInt(), qRound(from.x() + 80));
}

// Its text and background are parts of the button, with names of Qt's or none.
TEST_F(QuickRecordingTest, AClickOnAButtonsTextIsTheButtons)
{
    start();
    person.click(shown, QPointF(60, 120));
    EXPECT_EQ(lines(stop()).join(u'\n').toStdString(), R"(input_click {"object":"#reset"})");
}

// The review of 1.25.0: a delegate is a button too, but a field in it takes its own text.
TEST_F(QuickRecordingTest, AFieldInADelegateIsNotTheDelegate)
{
    auto *amount = shown->findChild<QQuickItem *>(QStringLiteral("amount"));
    ASSERT_NE(amount, nullptr);
    start();
    person.click(shown, amount->mapToScene(QPointF(100, amount->height() / 2)));
    ASSERT_TRUE(QTest::qWaitFor([&] { return amount->hasActiveFocus(); }));
    QTest::keyClick(shown, Qt::Key_1);
    QTest::keyClick(shown, Qt::Key_2);
    const QString text = lines(stop()).join(u'\n');
    EXPECT_TRUE(text.contains(QStringLiteral(R"(input_text {"object":"#amount","text":"12"})")))
            << text.toStdString();
    EXPECT_FALSE(text.contains(QStringLiteral("#row"))) << text.toStdString();
}
