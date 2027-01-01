// action_list, and finding actions in closed menus.

#include "guifixture.h"

#include <sonde/objecttree.h>

#include <QtCore/QRegularExpression>
#include <QtGui/QAction>
#include <QtWidgets/QMenu>
#include <QtWidgets/QMenuBar>
#include <QtWidgets/QToolBar>
#include <QtTest/QTest>

#include <memory>

using namespace Sonde;
using namespace SondeTest;

namespace {

/// @brief GuiTest plus a closed "Edit" menu (with a submenu) and a tool bar on the form.
class ActionTest : public GuiTest
{
protected:
    /// @brief Builds the menu and tool bar.
    void SetUp() override
    {
        GuiTest::SetUp();
        menu = new QMenu(QStringLiteral("&Edit"), form.get());
        undo = menu->addAction(QStringLiteral("&Undo"));
        undo->setObjectName(QStringLiteral("undoAction"));
        undo->setShortcut(QKeySequence(QStringLiteral("Ctrl+Z")));
        QObject::connect(undo, &QAction::triggered, [this] { ++undone; });
        menu->addSeparator();
        auto *wrap = menu->addAction(QStringLiteral("Word &wrap"));
        wrap->setCheckable(true);
        wrap->setChecked(true);
        menu->addAction(QStringLiteral("&Paste"))->setEnabled(false);
        menu->addAction(QStringLiteral("Secret"))->setVisible(false);
        QMenu *recent = menu->addMenu(QStringLiteral("&Recent"));
        recent->addAction(QStringLiteral("notes.txt"));
        auto *bar = new QToolBar(form.get());
        bar->setObjectName(QStringLiteral("mainBar"));
        bar->addAction(undo);
    }

    QMenu *menu = nullptr; ///< The closed "Edit" menu.
    QAction *undo = nullptr; ///< "Undo", Ctrl+Z, also on the tool bar.
    int undone = 0; ///< Times undo was triggered.
};

} // namespace

TEST_F(ActionTest, ListsActionsInClosedMenus)
{
    ASSERT_FALSE(menu->isVisible());
    const QJsonArray all = call(QStringLiteral("action_list"), { })
                                   .value(QStringLiteral("structuredContent"))
                                   .toObject()
                                   .value(QStringLiteral("actions"))
                                   .toArray();
    const auto named = [&](const QString &text) {
        for (const auto &v : all) {
            if (v.toObject().value(QStringLiteral("text")).toString() == text)
                return v.toObject();
        }
        return QJsonObject();
    };
    const auto field = [&](const QString &text, const QString &key) {
        return named(text).value(key);
    };
    EXPECT_EQ(field(QStringLiteral("Undo"), QStringLiteral("objectName")).toString(),
              QStringLiteral("undoAction"));
    EXPECT_EQ(field(QStringLiteral("Undo"), QStringLiteral("shortcut")).toString(),
              QStringLiteral("Ctrl+Z"));
    EXPECT_EQ(field(QStringLiteral("Undo"), QStringLiteral("location")).toString(),
              QStringLiteral("Edit, toolbar mainBar"));
    EXPECT_EQ(field(QStringLiteral("Word wrap"), QStringLiteral("location")).toString(),
              QStringLiteral("Edit"));
    EXPECT_TRUE(field(QStringLiteral("Word wrap"), QStringLiteral("checked")).toBool());
    EXPECT_FALSE(field(QStringLiteral("Paste"), QStringLiteral("enabled")).toBool(true));
    // Qt disables hidden actions.
    EXPECT_FALSE(field(QStringLiteral("Secret"), QStringLiteral("enabled")).toBool(true));
    EXPECT_FALSE(field(QStringLiteral("Secret"), QStringLiteral("visible")).toBool(true));
    EXPECT_EQ(field(QStringLiteral("notes.txt"), QStringLiteral("location")).toString(),
              QStringLiteral("Edit > Recent"));
    // Not the menus' own entries, nor the separator.
    EXPECT_TRUE(named(QStringLiteral("Recent")).isEmpty());
    EXPECT_TRUE(named(QStringLiteral("Edit")).isEmpty());
    EXPECT_TRUE(named(QString()).isEmpty());

    const QJsonObject r = call(QStringLiteral("action_list"),
                               { { QStringLiteral("text"), QStringLiteral("undo") } });
    const QJsonArray undoActions = r.value(QStringLiteral("structuredContent"))
                                           .toObject()
                                           .value(QStringLiteral("actions"))
                                           .toArray();
    ASSERT_EQ(undoActions.size(), 1);
    EXPECT_EQ(undoActions.at(0).toObject().value(QStringLiteral("shortcut")).toString(),
              QStringLiteral("Ctrl+Z"));
    EXPECT_EQ(undoActions.at(0).toObject().value(QStringLiteral("id")).toString(),
              ObjectTree::idFor(undo));
}

TEST_F(ActionTest, TriggeringByIdRunsTheCommand)
{
    const QString t = text(QStringLiteral("object_invoke"),
                           { { QStringLiteral("object"), ObjectTree::idFor(undo) },
                             { QStringLiteral("method"), QStringLiteral("trigger") } });
    EXPECT_TRUE(t.startsWith(QStringLiteral("Invoked"))) << t.toStdString();
    EXPECT_EQ(undone, 1);
}

TEST_F(ActionTest, ClickingAnActionClicksItsButton)
{
    // An action on a tool bar is clicked through its button there; one only in a closed
    // menu isn't shown as a button, and the error says how to run it instead.
    form->findChild<QToolBar *>(QStringLiteral("mainBar"))->show();
    const QString clicked = text(QStringLiteral("input_click"),
                                 { { QStringLiteral("object"), QStringLiteral("undoAction") } });
    EXPECT_TRUE(clicked.contains(QStringLiteral("QToolButton"))) << clicked.toStdString();
    EXPECT_EQ(undone, 1);

    QAction *wrap = menu->actions().at(2);
    wrap->setObjectName(QStringLiteral("wrapAction"));
    const QJsonObject args{ { QStringLiteral("object"), QStringLiteral("wrapAction") } };
    EXPECT_TRUE(fails(QStringLiteral("input_click"), args));
    const QString why = text(QStringLiteral("input_click"), args);
    EXPECT_TRUE(why.contains(QStringLiteral("isn't shown as a button"))) << why.toStdString();
    EXPECT_TRUE(why.contains(QStringLiteral("\"method\": \"trigger\""))) << why.toStdString();
    EXPECT_TRUE(wrap->isChecked());
}

TEST_F(ActionTest, TheRefusalNamesTheEntriesThatOpenItsMenu)
{
    // Rough edge of 2027-01-01: "click through its menu" didn't say how. An action in a
    // closed submenu of a menu bar's menu: the refusal names each entry to click, and doing
    // as it says runs the action.
    auto *menus = new QMenuBar(form.get());
    menus->addMenu(menu);
    menus->show();
    QApplication::processEvents();
    QAction *notes = menu->findChild<QMenu *>()->actions().constFirst();
    notes->setObjectName(QStringLiteral("notesAction"));
    int opened = 0;
    QObject::connect(notes, &QAction::triggered, [&opened] { ++opened; });

    const QJsonObject args{ { QStringLiteral("object"), QStringLiteral("notesAction") } };
    const QString why = text(QStringLiteral("input_click"), args);
    EXPECT_TRUE(why.contains(QStringLiteral("click through its menu: "))) << why.toStdString();
    EXPECT_TRUE(why.contains(QStringLiteral("(\"Edit\"), then "))) << why.toStdString();
    EXPECT_TRUE(why.contains(QStringLiteral("(\"Recent\"), then "))) << why.toStdString();
    QStringList steps;
    static const QRegularExpression step(QStringLiteral(R"(input_click (\{[^}]*\}))"));
    for (auto it = step.globalMatch(why); it.hasNext();)
        steps << it.next().captured(1);
    ASSERT_EQ(steps.size(), 3) << why.toStdString();
    for (const QString &s : steps) {
        const QString clicked =
                text(QStringLiteral("input_click"), QJsonDocument::fromJson(s.toUtf8()).object());
        EXPECT_FALSE(clicked.contains(QStringLiteral("isn't shown"))) << clicked.toStdString();
    }
    EXPECT_EQ(opened, 1) << why.toStdString();
}

TEST_F(ActionTest, AnActionInNoMenuBarIsRunOrOpened)
{
    // A menu no menu bar opens, such as a context menu: no entries to name.
    QAction *notes = menu->findChild<QMenu *>()->actions().constFirst();
    notes->setObjectName(QStringLiteral("notesAction"));
    const QString why = text(QStringLiteral("input_click"),
                             { { QStringLiteral("object"), QStringLiteral("notesAction") } });
    EXPECT_TRUE(why.contains(QStringLiteral("or open its menu and click it there")))
            << why.toStdString();
}

// Design 0145: an application may keep the actions of a menu it deleted. A spec that matches
// one of them and the one in the menu open now means the one on screen.
TEST_F(ActionTest, ASpecPrefersTheActionOnScreen)
{
    auto *owner = new QWidget(form.get());
    auto *leftover = new QAction(QStringLiteral("t&arget"), owner);
    auto *live = new QAction(QStringLiteral("t&arget"), owner);
    QMenu folders(form.get());
    folders.addAction(live);
    const QString spec = QStringLiteral("QAction[text=target]");
    const auto found = [&] { return ObjectTree::find(spec).value_or(nullptr); };

    // Neither is on screen: the first, as before. A window's action, there for its
    // shortcut, isn't on screen either.
    EXPECT_EQ(found(), leftover);
    form->addAction(live);
    EXPECT_EQ(found(), leftover);
    form->removeAction(live);

    folders.popup(form->mapToGlobal(QPoint(20, 20)));
    ASSERT_TRUE(QTest::qWaitForWindowExposed(&folders));
    EXPECT_EQ(found(), live);
    const QString note =
            QStringLiteral("Note: '%1' matched 2 objects; used %2, the first one on screen. "
                           "Others: %3.")
                    .arg(spec, ObjectTree::idFor(live), ObjectTree::idFor(leftover));
    const QString t =
            text(QStringLiteral("object_inspect"), { { QStringLiteral("object"), spec } });
    EXPECT_TRUE(t.contains(note)) << t.toStdString();
    folders.hide();
    EXPECT_EQ(found(), leftover);

    // On a tool bar, as a button; not while the bar is too narrow to show it.
    auto *bar = form->findChild<QToolBar *>(QStringLiteral("mainBar"));
    bar->addAction(live);
    bar->show();
    const QWidget *shownBy = bar->widgetForAction(live);
    ASSERT_NE(shownBy, nullptr);
    bar->resize(30, 30);
    ASSERT_TRUE(QTest::qWaitFor([&] { return !shownBy->isVisible(); }));
    EXPECT_EQ(found(), leftover);
    bar->resize(400, 30);
    ASSERT_TRUE(QTest::qWaitFor([&] { return shownBy->isVisible(); }));
    EXPECT_EQ(found(), live);
}

// Design 0145: only among actions. A spec that found a widget still finds it.
TEST_F(ActionTest, AnActionOnScreenDoesNotComeBeforeAWidget)
{
    auto *owner = new QWidget(form.get());
    owner->setProperty("tag", QStringLiteral("save"));
    owner->show();
    auto *live = new QAction(QStringLiteral("Save"), owner);
    live->setProperty("tag", QStringLiteral("save"));
    auto *bar = form->findChild<QToolBar *>(QStringLiteral("mainBar"));
    bar->addAction(live);
    bar->show();
    EXPECT_EQ(ObjectTree::find(QStringLiteral("[tag=save]")).value_or(nullptr), owner);
}

TEST_F(ActionTest, ClickingAnActionInAnOpenMenuClicksItsEntry)
{
    // With the menu open, the action is clicked where the menu shows it; the menu gets the
    // press, and that is no miss.
    menu->popup(form->mapToGlobal(QPoint(10, 10)));
    ASSERT_TRUE(QTest::qWaitForWindowExposed(menu));
    QAction *wrap = menu->actions().at(2);
    wrap->setObjectName(QStringLiteral("wrapAction"));
    const QString clicked = text(QStringLiteral("input_click"),
                                 { { QStringLiteral("object"), QStringLiteral("wrapAction") } });
    EXPECT_TRUE(clicked.startsWith(QStringLiteral("Clicked"))) << clicked.toStdString();
    EXPECT_TRUE(
            clicked.contains(QStringLiteral("press, release: ") + ObjectTree::describeBrief(menu)))
            << clicked.toStdString();
    EXPECT_FALSE(clicked.contains(QStringLiteral("did not reach"))) << clicked.toStdString();
    EXPECT_FALSE(wrap->isChecked())
            << clicked.toStdString() << "\nmenu visible: " << menu->isVisible() << ", active: "
            << (menu->activeAction() ? menu->activeAction()->text().toStdString() : "none");

    // A submenu's own entry opens it.
    menu->popup(form->mapToGlobal(QPoint(10, 10)));
    ASSERT_TRUE(QTest::qWaitForWindowExposed(menu));
    auto *recent = menu->findChild<QMenu *>();
    ASSERT_NE(recent, nullptr);
    recent->menuAction()->setObjectName(QStringLiteral("recentEntry"));
    const QString opened = text(QStringLiteral("input_click"),
                                { { QStringLiteral("object"), QStringLiteral("recentEntry") } });
    EXPECT_FALSE(opened.contains(QStringLiteral("did not reach"))) << opened.toStdString();
    EXPECT_TRUE(QTest::qWaitFor([recent] { return recent->isVisible(); })) << opened.toStdString();
    recent->close();
    menu->close();
}

TEST_F(ActionTest, FiltersByWindowAndText)
{
    EXPECT_TRUE(text(QStringLiteral("action_list"),
                     { { QStringLiteral("window"), QStringLiteral("Form Window") } })
                        .contains(QStringLiteral("Undo")));
    EXPECT_FALSE(text(QStringLiteral("action_list"),
                      { { QStringLiteral("window"), QStringLiteral("Quick Window") } })
                         .contains(QStringLiteral("Undo")));
    EXPECT_TRUE(fails(QStringLiteral("action_list"),
                      { { QStringLiteral("window"), QStringLiteral("no such window") } }));
    EXPECT_TRUE(text(QStringLiteral("action_list"),
                     { { QStringLiteral("text"), QStringLiteral("zzz") } })
                        .startsWith(QStringLiteral("No actions found")));
}

TEST_F(ActionTest, ObjectTreeNamesTheClosedMenuFirst)
{
    const QString t = text(QStringLiteral("object_tree"),
                           { { QStringLiteral("root"), QStringLiteral("form") } });
    const qsizetype note = t.indexOf(QStringLiteral("hidden subtree(s) omitted: "));
    ASSERT_GE(note, 0) << t.toStdString();
    // The closed menu, with its actions, comes before any other hidden subtree.
    EXPECT_TRUE(t.mid(note).contains(QStringLiteral("omitted: ") + ObjectTree::idFor(menu)))
            << t.toStdString();
    EXPECT_TRUE(t.contains(QStringLiteral("QAction"))) << t.toStdString();
    EXPECT_TRUE(text(QStringLiteral("object_tree"),
                     { { QStringLiteral("className"), QStringLiteral("QAction") } })
                        .contains(QStringLiteral("#undoAction")));
}

TEST_F(ActionTest, ObjectTreeFoldsAWindowsActionsIntoOneLine)
{
    for (int i = 0; i < 3; ++i)
        form->addAction(new QAction(QStringLiteral("Window action %1").arg(i), form.get()));
    const QString t = text(QStringLiteral("object_tree"),
                           { { QStringLiteral("root"), QStringLiteral("form") } });
    EXPECT_FALSE(t.contains(QStringLiteral("Window action"))) << t.toStdString();
    EXPECT_TRUE(t.contains(QStringLiteral("\n  3 QAction children: action_list lists them")))
            << t.toStdString();

    // Asked for by class, they are listed.
    const QString actions = text(QStringLiteral("object_tree"),
                                 { { QStringLiteral("root"), QStringLiteral("form") },
                                   { QStringLiteral("className"), QStringLiteral("QAction") } });
    EXPECT_TRUE(actions.contains(QStringLiteral("Window action 1"))) << actions.toStdString();
    EXPECT_FALSE(actions.contains(QStringLiteral("action_list"))) << actions.toStdString();
}

TEST_F(GuiTest, ListsQuickControlsActions)
{
    QQmlComponent component(&engine);
    component.setData("import QtQuick\nimport QtQuick.Controls\n"
                      "Item { Action { objectName: 'refresh'; text: '&Refresh'; shortcut: 'F5' } }",
                      QUrl());
    const std::unique_ptr<QObject> item(component.create());
    if (!item) {
        GTEST_SKIP() << "QtQuick.Controls is not installed: "
                     << component.errorString().toStdString();
    }
    qobject_cast<QQuickItem *>(item.get())->setParentItem(quick->contentItem());
    const QJsonArray found = call(QStringLiteral("action_list"),
                                  { { QStringLiteral("text"), QStringLiteral("refresh") } })
                                     .value(QStringLiteral("structuredContent"))
                                     .toObject()
                                     .value(QStringLiteral("actions"))
                                     .toArray();
    ASSERT_EQ(found.size(), 1);
    const QJsonObject refresh = found.at(0).toObject();
    EXPECT_EQ(refresh.value(QStringLiteral("objectName")).toString(), QStringLiteral("refresh"));
    EXPECT_EQ(refresh.value(QStringLiteral("text")).toString(), QStringLiteral("Refresh"));
    EXPECT_EQ(refresh.value(QStringLiteral("shortcut")).toString(), QStringLiteral("F5"));
}

// An action owned by an object outside the tree, as KDE's KActionCollection is (a QObject
// with no parent), is listed through the menu that shows it, and runs by its id.
TEST_F(ActionTest, AnActionOwnedOutsideTheTreeIsListedThroughItsMenu)
{
    const auto collection = std::make_unique<QObject>(); // like a KActionCollection
    auto *quit = new QAction(QStringLiteral("&Quit"), collection.get());
    quit->setObjectName(QStringLiteral("file_quit"));
    int quits = 0;
    QObject::connect(quit, &QAction::triggered, quit, [&quits] { ++quits; });
    menu->addAction(quit);

    const QJsonArray listed = call(QStringLiteral("action_list"),
                                   { { QStringLiteral("text"), QStringLiteral("quit") } })
                                      .value(QStringLiteral("structuredContent"))
                                      .toObject()
                                      .value(QStringLiteral("actions"))
                                      .toArray();
    ASSERT_EQ(listed.size(), 1);
    const QJsonObject entry = listed.at(0).toObject();
    EXPECT_EQ(entry.value(QStringLiteral("location")).toString(), QStringLiteral("Edit"));
    const QString t = text(QStringLiteral("object_invoke"),
                           { { QStringLiteral("object"), entry.value(QStringLiteral("id")) },
                             { QStringLiteral("method"), QStringLiteral("trigger") } });
    EXPECT_TRUE(t.startsWith(QStringLiteral("Invoked"))) << t.toStdString();
    EXPECT_EQ(quits, 1);
}

// Such an action is found by its objectName too, as object_inspect {"object": "file_quit"}
// would be in a KDE application (design 0100).
TEST_F(ActionTest, AnActionOwnedOutsideTheTreeIsFoundByName)
{
    const auto collection = std::make_unique<QObject>(); // like a KActionCollection
    auto *quit = new QAction(QStringLiteral("&Quit"), collection.get());
    quit->setObjectName(QStringLiteral("file_quit"));
    menu->addAction(quit);

    const QString t =
            text(QStringLiteral("object_inspect"),
                 { { QStringLiteral("object"), QStringLiteral("file_quit") },
                   { QStringLiteral("properties"), QJsonArray{ QStringLiteral("text") } } });
    EXPECT_TRUE(t.startsWith(ObjectTree::describeBrief(quit))) << t.toStdString();
    EXPECT_TRUE(t.contains(QStringLiteral("text: QString = \"&Quit\""))) << t.toStdString();
    EXPECT_TRUE(text(QStringLiteral("object_inspect"),
                     { { QStringLiteral("object"), QStringLiteral("no_such_action") } })
                        .contains(QStringLiteral("No object matches")));
}
