// Which action a shortcut triggers (design 0154): input_keys' dryRun, and a shortcut that is
// ambiguous.

#include "guifixture.h"

#include <QtGui/QAction>
#include <QtGui/QShortcut>
#include <QtQml/QQmlComponent>
#include <QtQml/QQmlEngine>
#include <QtQuick/QQuickItem>
#include <QtQuick/QQuickWindow>
#include <QtWidgets/QDialog>
#include <QtWidgets/QMenu>
#include <QtWidgets/QMenuBar>
#include <QtTest/QTest>

using namespace Sonde;
using namespace SondeTest;

namespace {

/// @brief GuiTest with actions on the form, and what they were triggered by.
class ShortcutTest : public GuiTest
{
protected:
    /// @brief Adds an action to @p owner; triggering it adds its name to triggered.
    QAction *add(QWidget *owner, const QString &called, const QString &keys,
                 Qt::ShortcutContext context = Qt::WindowShortcut)
    {
        auto *action = new QAction(called, owner);
        action->setObjectName(called);
        action->setShortcut(QKeySequence(keys));
        action->setShortcutContext(context);
        owner->addAction(action);
        QObject::connect(action, &QAction::triggered, action,
                         [this, called] { triggered << called; });
        return action;
    }

    /// @brief input_keys' result for @p keys pressed in the form, or asked about.
    QJsonObject keys(const QString &pressed, bool dryRun)
    {
        QJsonObject args{ { QStringLiteral("keys"), pressed },
                          { QStringLiteral("window"), QStringLiteral("Form Window") } };
        if (dryRun)
            args.insert(QStringLiteral("dryRun"), true);
        return call(QStringLiteral("input_keys"), args);
    }

    /// @brief The structured result of a dry run of @p pressed; its text goes to said.
    QJsonObject dryRun(const QString &pressed)
    {
        const QJsonObject result = keys(pressed, true);
        said = result.value(QStringLiteral("content"))
                       .toArray()
                       .at(0)
                       .toObject()
                       .value(QStringLiteral("text"))
                       .toString();
        return result.value(QStringLiteral("structuredContent")).toObject();
    }

    /// @brief The "result" of a dry run of @p pressed.
    QString outcome(const QString &pressed)
    {
        return dryRun(pressed).value(QStringLiteral("result")).toString();
    }

    /// @brief Whether the last dry run said @p text.
    bool saidThat(const char *text) const { return said.contains(QString::fromUtf8(text)); }

    QStringList triggered; ///< The names of the actions triggered.
    QString said; ///< The last dry run's text.
};

} // namespace

TEST_F(ShortcutTest, ADryRunNamesTheActionAndTriggersNothing)
{
    add(form.get(), QStringLiteral("save"), QStringLiteral("Ctrl+S"));
    const QJsonObject result = dryRun(QStringLiteral("Ctrl+S"));
    EXPECT_EQ(result.value(QStringLiteral("result")).toString(), QStringLiteral("triggers"));
    EXPECT_EQ(result.value(QStringLiteral("objects")).toArray().size(), 1);
    EXPECT_TRUE(saidThat("Ctrl+S would trigger ")) << said.toStdString();
    EXPECT_TRUE(saidThat("QAction#save")) << said.toStdString();
    EXPECT_TRUE(saidThat("Nothing was pressed.")) << said.toStdString();
    EXPECT_TRUE(triggered.isEmpty());
    EXPECT_EQ(QGuiApplication::keyboardModifiers(), Qt::NoModifier);
    (void)keys(QStringLiteral("Ctrl+S"), false);
    EXPECT_EQ(triggered, QStringList{ QStringLiteral("save") });
}

TEST_F(ShortcutTest, ActionsOfTwoViewsDontClash)
{
    add(edit, QStringLiteral("findHere"), QStringLiteral("Ctrl+F"), Qt::WidgetWithChildrenShortcut);
    add(button, QStringLiteral("findThere"), QStringLiteral("Ctrl+F"),
        Qt::WidgetWithChildrenShortcut);
    edit->setFocus();
    const QJsonObject result = dryRun(QStringLiteral("Ctrl+F"));
    EXPECT_EQ(result.value(QStringLiteral("result")).toString(), QStringLiteral("triggers"));
    EXPECT_TRUE(saidThat("QAction#findHere")) << said.toStdString();
    EXPECT_TRUE(saidThat("Not now: ")) << said.toStdString();
    EXPECT_TRUE(saidThat("QAction#findThere")) << said.toStdString();
    EXPECT_TRUE(saidThat("only with the focus in ")) << said.toStdString();
    const QJsonObject other = result.value(QStringLiteral("others")).toArray().at(0).toObject();
    EXPECT_EQ(other.value(QStringLiteral("context")).toString(),
              QStringLiteral("WidgetWithChildrenShortcut"));
    EXPECT_TRUE(other.value(QStringLiteral("enabled")).toBool());
    EXPECT_EQ(other.value(QStringLiteral("addedTo")).toArray().size(), 1);
}

TEST_F(ShortcutTest, ADryRunNamesAllThatClashAndLeavesTheNextPressAsItWas)
{
    for (const char *called : { "one", "two", "three" })
        add(form.get(), QString::fromLatin1(called), QStringLiteral("Ctrl+G"));
    const auto receiver = [this] {
        // Qt gives an ambiguous shortcut to each in turn.
        const QString reply = keys(QStringLiteral("Ctrl+G"), false)
                                      .value(QStringLiteral("content"))
                                      .toArray()
                                      .at(0)
                                      .toObject()
                                      .value(QStringLiteral("text"))
                                      .toString();
        return reply.section(QStringLiteral("nothing triggered) "), 1).section(u';', 0, 0);
    };
    const QString first = receiver();
    const QString second = receiver();
    EXPECT_NE(first, second);
    const QJsonObject result = dryRun(QStringLiteral("Ctrl+G"));
    EXPECT_EQ(result.value(QStringLiteral("result")).toString(), QStringLiteral("ambiguous"));
    EXPECT_EQ(result.value(QStringLiteral("objects")).toArray().size(), 3) << said.toStdString();
    EXPECT_TRUE(result.value(QStringLiteral("others")).toArray().isEmpty());
    const QString third = receiver();
    EXPECT_NE(third, first);
    EXPECT_NE(third, second);
    EXPECT_EQ(receiver(), first);
    EXPECT_TRUE(triggered.isEmpty());
}

TEST_F(ShortcutTest, APressSaysThatAnAmbiguousShortcutTriggeredNothing)
{
    add(form.get(), QStringLiteral("one"), QStringLiteral("Ctrl+G"));
    QShortcut two(QKeySequence(QStringLiteral("Ctrl+G")), form.get());
    two.setObjectName(QStringLiteral("two"));
    const QJsonObject result = keys(QStringLiteral("Ctrl+G"), false);
    const QString reply = result.value(QStringLiteral("content"))
                                  .toArray()
                                  .at(0)
                                  .toObject()
                                  .value(QStringLiteral("text"))
                                  .toString();
    EXPECT_TRUE(reply.contains(QStringLiteral("(ambiguous shortcut, nothing triggered) ")))
            << reply.toStdString();
    EXPECT_TRUE(reply.contains(QStringLiteral("; also "))) << reply.toStdString();
    EXPECT_TRUE(reply.contains(QStringLiteral("QAction#one"))) << reply.toStdString();
    EXPECT_TRUE(reply.contains(QStringLiteral("QShortcut#two"))) << reply.toStdString();
    const QJsonObject clash = result.value(QStringLiteral("structuredContent"))
                                      .toObject()
                                      .value(QStringLiteral("ambiguousShortcut"))
                                      .toObject();
    EXPECT_EQ(clash.value(QStringLiteral("keys")).toString(), QStringLiteral("Ctrl+G"));
    EXPECT_EQ(clash.value(QStringLiteral("objects")).toArray().size(), 2);
    EXPECT_TRUE(triggered.isEmpty());
}

TEST_F(ShortcutTest, SaysWhyNoneIsTriggered)
{
    add(form.get(), QStringLiteral("off"), QStringLiteral("Ctrl+D"))->setEnabled(false);
    EXPECT_EQ(outcome(QStringLiteral("Ctrl+D")), QStringLiteral("none"));
    EXPECT_TRUE(saidThat("(disabled; in the window of ")) << said.toStdString();
    // An action that belongs to a widget, but was never added to one: its shortcut never works.
    auto *forgotten = new QAction(QStringLiteral("forgotten"), form.get());
    forgotten->setShortcut(QKeySequence(QStringLiteral("Ctrl+E")));
    EXPECT_EQ(outcome(QStringLiteral("Ctrl+Shift+F9")), QStringLiteral("none"));
    EXPECT_FALSE(saidThat("Not now")) << said.toStdString();
    forgotten->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+F9")));
    EXPECT_EQ(outcome(QStringLiteral("Ctrl+Shift+F9")), QStringLiteral("none"));
    EXPECT_TRUE(saidThat("added to no widget")) << said.toStdString();
}

TEST_F(ShortcutTest, ANamelessShortcutIsNamedByWhatItBelongsTo)
{
    const QShortcut nameless(QKeySequence(QStringLiteral("Ctrl+J")), form.get());
    EXPECT_EQ(outcome(QStringLiteral("Ctrl+J")), QStringLiteral("triggers"));
    EXPECT_TRUE(saidThat("QShortcut of ")) << said.toStdString();
}

TEST_F(ShortcutTest, ATextFieldKeepsItsEditingKeys)
{
    add(form.get(), QStringLiteral("undo"), QStringLiteral("Ctrl+Z"));
    edit->setFocus();
    const QString before = edit->text();
    EXPECT_EQ(outcome(QStringLiteral("Ctrl+Z")), QStringLiteral("kept"));
    EXPECT_TRUE(saidThat("QLineEdit#edit")) << said.toStdString();
    EXPECT_TRUE(saidThat("QAction#undo")) << said.toStdString();
    EXPECT_EQ(outcome(QStringLiteral("A")), QStringLiteral("kept")) << said.toStdString();
    EXPECT_EQ(edit->text(), before);
    button->setFocus();
    EXPECT_EQ(outcome(QStringLiteral("Ctrl+Z")), QStringLiteral("triggers"));
}

TEST_F(ShortcutTest, AChordIsTriedWholeAndNotLeftBegun)
{
    add(form.get(), QStringLiteral("comment"), QStringLiteral("Ctrl+M, Ctrl+J"));
    add(form.get(), QStringLiteral("jump"), QStringLiteral("Ctrl+J"));
    EXPECT_EQ(outcome(QStringLiteral("Ctrl+M, Ctrl+J")), QStringLiteral("triggers"));
    EXPECT_TRUE(saidThat("QAction#comment")) << said.toStdString();
    EXPECT_EQ(outcome(QStringLiteral("Ctrl+M, Ctrl+U")), QStringLiteral("ends"));
    EXPECT_EQ(outcome(QStringLiteral("Ctrl+M")), QStringLiteral("begins"));
    // Were the chord still begun, this would be its second key.
    (void)keys(QStringLiteral("Ctrl+J"), false);
    EXPECT_EQ(triggered, QStringList{ QStringLiteral("jump") });
    // Not a chord: what the first key does may change what the second would.
    const QJsonObject two = dryRun(QStringLiteral("Ctrl+J, Ctrl+M"));
    EXPECT_EQ(two.value(QStringLiteral("keys")).toString(), QStringLiteral("Ctrl+J"));
    EXPECT_TRUE(saidThat("weren't tried")) << said.toStdString();
}

TEST_F(ShortcutTest, AMenusActionIsMatchedWhileTheMenuIsClosed)
{
    auto *bar = new QMenuBar(form.get());
    bar->setNativeMenuBar(false);
    bar->show();
    QMenu *menu = bar->addMenu(QStringLiteral("&File"));
    QAction *open = menu->addAction(QStringLiteral("Open"));
    open->setObjectName(QStringLiteral("open"));
    open->setShortcut(QKeySequence(QStringLiteral("Ctrl+O")));
    EXPECT_EQ(outcome(QStringLiteral("Ctrl+O")), QStringLiteral("triggers"));
    EXPECT_TRUE(saidThat("QAction#open")) << said.toStdString();
}

TEST_F(ShortcutTest, AModalDialogStopsTheWindowsShortcuts)
{
    add(form.get(), QStringLiteral("save"), QStringLiteral("Ctrl+S"));
    QDialog dialog(form.get());
    dialog.setModal(true);
    dialog.show();
    ASSERT_TRUE(QTest::qWaitForWindowActive(&dialog, 5000));
    EXPECT_EQ(outcome(QStringLiteral("Ctrl+S")), QStringLiteral("none")) << said.toStdString();
    EXPECT_TRUE(saidThat("QAction#save")) << said.toStdString();
    dialog.close();
    form->activateWindow(); // the offscreen platform leaves no window active
    ASSERT_TRUE(QTest::qWaitForWindowActive(form.get(), 5000));
    EXPECT_EQ(outcome(QStringLiteral("Ctrl+S")), QStringLiteral("triggers")) << said.toStdString();
}

TEST_F(ShortcutTest, ADryRunInAnInactiveWindowIsMatchedAsIfItWereActive)
{
    add(form.get(), QStringLiteral("save"), QStringLiteral("Ctrl+S"));
    quick->requestActivate();
    ASSERT_TRUE(QTest::qWaitForWindowActive(quick.get(), 5000));
    ASSERT_FALSE(form->isActiveWindow());
    EXPECT_EQ(outcome(QStringLiteral("Ctrl+S")), QStringLiteral("triggers")) << said.toStdString();
    EXPECT_TRUE(triggered.isEmpty());
}

TEST_F(ShortcutTest, ADryRunDoesntMoveTheFocus)
{
    EXPECT_TRUE(fails(QStringLiteral("input_keys"),
                      { { QStringLiteral("keys"), QStringLiteral("Ctrl+S") },
                        { QStringLiteral("object"), QStringLiteral("button") },
                        { QStringLiteral("dryRun"), true } }));
    EXPECT_TRUE(edit->hasFocus());
}

TEST_F(ShortcutTest, QtQuicksShortcutsAreMatchedToo)
{
    QQmlComponent component(qmlEngine(quick->contentItem()) ? qmlEngine(quick->contentItem())
                                                            : new QQmlEngine(quick.get()));
    component.setData(
            "import QtQuick\nItem {\n"
            "Shortcut { objectName: 'a'; sequence: 'Ctrl+G' }\n"
            "Shortcut { objectName: 'b'; sequence: 'Ctrl+G'; enabled: other.on }\n"
            "Shortcut { objectName: 'copy'; sequence: StandardKey.Copy; enabled: false }\n"
            "QtObject { id: other; property bool on: false }\n}",
            { });
    const std::unique_ptr<QObject> made(component.create());
    auto *item = qobject_cast<QQuickItem *>(made.get());
    ASSERT_TRUE(item) << component.errorString().toStdString();
    item->setParentItem(quick->contentItem());
    item->setParent(quick->contentItem());
    quick->requestActivate();
    ASSERT_TRUE(QTest::qWaitForWindowActive(quick.get(), 5000));
    const auto ask = [&](const char *pressed) {
        const QJsonObject result = call(QStringLiteral("input_keys"),
                                        { { QStringLiteral("keys"), QString::fromLatin1(pressed) },
                                          { QStringLiteral("window"), quick->title() },
                                          { QStringLiteral("dryRun"), true } });
        said = result.value(QStringLiteral("content"))
                       .toArray()
                       .at(0)
                       .toObject()
                       .value(QStringLiteral("text"))
                       .toString();
        return result.value(QStringLiteral("structuredContent"))
                .toObject()
                .value(QStringLiteral("result"))
                .toString();
    };
    EXPECT_EQ(ask("Ctrl+G"), QStringLiteral("triggers")) << said.toStdString();
    EXPECT_TRUE(saidThat("(disabled; ")) << said.toStdString();
    item->findChild<QObject *>(QStringLiteral("b"))->setProperty("enabled", true);
    EXPECT_EQ(ask("Ctrl+G"), QStringLiteral("ambiguous")) << said.toStdString();
    EXPECT_EQ(ask("Ctrl+C"), QStringLiteral("none")) << said.toStdString();
    EXPECT_TRUE(saidThat("#copy")) << said.toStdString();
}
