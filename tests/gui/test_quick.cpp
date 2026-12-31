// Sonde::Quick integration specifics.

#include "guifixture.h"

#include <QtCore/QTimer>

#include "quickintegration_p.h"

#include <sonde/guiintegration.h>
#include <sonde/objecttree.h>

#include <QtCore/QJsonArray>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonDocument>
#include <QtCore/QPointer>
#include <QtCore/QTemporaryDir>
#include <QtCore/QThread>
#include <QtQml/QJSEngine>
#include <QtQml/QQmlComponent>
#include <QtQuick/QQuickItem>

using namespace Sonde;
using namespace SondeTest;

TEST_F(GuiTest, AnEngineThatExistsIsFound)
{
    // What installQuickIntegration() checks to say that it was called too late (design
    // 0031): the fixture's Qt Quick window shows items from a QML engine.
    EXPECT_TRUE(qmlEngineExists());
}

TEST_F(GuiTest, QuickVisualTree)
{
    const QObjectList kids = ObjectTree::children(quick.get());
    ASSERT_EQ(kids.size(), 1);
    EXPECT_EQ(kids.constFirst(), quick->contentItem());
    auto *box = quick->findChild<QQuickItem *>(QStringLiteral("box"));
    ASSERT_NE(box, nullptr);
    EXPECT_TRUE(ObjectTree::children(box).contains(
            quick->findChild<QQuickItem *>(QStringLiteral("boxArea"))));
    EXPECT_EQ(ObjectTree::find(QStringLiteral("quickWin/boxArea")),
              quick->findChild<QObject *>(QStringLiteral("boxArea")));

    const QString t = text(QStringLiteral("object_tree"),
                           { { QStringLiteral("root"), QStringLiteral("quickWin") } });
    EXPECT_TRUE(t.contains(QStringLiteral("#box")));
    const QString tree = t.left(t.indexOf(QStringLiteral("hidden subtree(s) omitted")));
    EXPECT_FALSE(tree.contains(QStringLiteral("#invisible")))
            << t.toStdString(); // only named in the note
}

TEST_F(GuiTest, QuickGeometryAndHitTest)
{
    auto *box = quick->findChild<QQuickItem *>(QStringLiteral("box"));
    const auto where = Gui::objectGeometry(box);
    ASSERT_TRUE(where) << where.error().message.toStdString();
    const auto [w, r] = *where;
    EXPECT_EQ(w, quick.get());
    EXPECT_EQ(r, QRectF(10, 10, 100, 50));
    const auto hidden =
            Gui::objectGeometry(quick->findChild<QQuickItem *>(QStringLiteral("invisible")));
    ASSERT_FALSE(hidden);
    EXPECT_TRUE(hidden.error().message.contains(QStringLiteral("hidden")));
    EXPECT_EQ(hidden.error().kind, ErrorKind::Failed);
    QQuickItem orphan;
    const auto nowhere = Gui::objectGeometry(&orphan);
    ASSERT_FALSE(nowhere);
    EXPECT_TRUE(nowhere.error().message.contains(QStringLiteral("not in a window")));

    EXPECT_EQ(Gui::objectAt(quick.get(), QPointF(20, 20)),
              quick->findChild<QObject *>(QStringLiteral("boxArea")));
    // Transparent items and empty space fall back to the window itself... or the content item.
    QObject *empty = Gui::objectAt(quick.get(), QPointF(270, 170));
    EXPECT_NE(empty, quick->findChild<QObject *>(QStringLiteral("transparent")));
    EXPECT_EQ(Gui::objectAt(quick.get(), QPointF(-5, -5)), quick.get());
    EXPECT_EQ(Gui::objectAt(form->windowHandle(), QPointF(1, 1)), form.get()); // not a Quick window
}

TEST_F(GuiTest, QuickHitTestFollowsPaintOrder)
{
    // A Pane's background (z -1) comes after its content item in childItems(),
    // but is drawn below it: the hit-test must find the button, not the background.
    QQmlComponent component(&engine);
    component.setData(R"(
        import QtQuick
        import QtQuick.Controls
        Window {
            width: 200; height: 120; visible: true
            Pane {
                objectName: "panel"; anchors.fill: parent
                Button { objectName: "save"; text: "Save..." }
            }
        })",
                      QUrl());
    const std::unique_ptr<QObject> win(component.create());
    auto *qw = qobject_cast<QQuickWindow *>(win.get());
    ASSERT_TRUE(qw) << component.errorString().toStdString();
    ASSERT_TRUE(QTest::qWaitForWindowExposed(qw));
    auto *save = win->findChild<QQuickItem *>(QStringLiteral("save"));
    ASSERT_NE(save, nullptr);
    const QPointF centre = save->mapToScene(QPointF(save->width() / 2, save->height() / 2));
    const QObject *hit = Gui::objectAt(qw, centre);
    bool inSave = false;
    for (const QObject *o = hit; o && !inSave; o = o->parent())
        inSave = o == save;
    EXPECT_TRUE(inSave) << ObjectTree::describe(hit).toStdString();

    // Nor is the background listed as stacked above the panel's content.
    const auto *panel = win->findChild<QQuickItem *>(QStringLiteral("panel"));
    auto *content = panel->property("contentItem").value<QQuickItem *>();
    ASSERT_NE(content, nullptr);
    const auto info = Gui::layoutInfo(content);
    ASSERT_TRUE(info);
    EXPECT_TRUE(info->value(QStringLiteral("itemsAbove")).toArray().isEmpty())
            << QJsonDocument(*info).toJson().toStdString();
}

TEST_F(GuiTest, QmlTypesMatchByTheirQmlName)
{
    // Qt names the class of a type written in QML "ControlPanel_QMLTYPE_<n>",
    // with a number that changes from run to run.
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const auto write = [&dir](const QString &fileName, const QByteArray &text) {
        QFile f(dir.filePath(fileName));
        ASSERT_TRUE(f.open(QIODevice::WriteOnly));
        f.write(text);
    };
    write(QStringLiteral("ControlPanel.qml"),
          "import QtQuick\nRectangle { width: 50; height: 50; property int speed: 3 }\n");
    write(QStringLiteral("Main.qml"),
          "import QtQuick\nWindow { objectName: \"panelWin\"; width: 100; height: 100; "
          "visible: true; ControlPanel { objectName: \"panel\" } }\n");
    QQmlComponent component(&engine, QUrl::fromLocalFile(dir.filePath(QStringLiteral("Main.qml"))));
    const std::unique_ptr<QObject> win(component.create());
    ASSERT_TRUE(win) << component.errorString().toStdString();
    auto *panel = win->findChild<QObject *>(QStringLiteral("panel"));
    ASSERT_NE(panel, nullptr);
    ASSERT_TRUE(QByteArray(panel->metaObject()->className()).startsWith("ControlPanel_QML"))
            << panel->metaObject()->className();

    EXPECT_TRUE(ObjectTree::isOfClass(panel, u"ControlPanel"));
    EXPECT_TRUE(ObjectTree::isOfClass(panel, u"QQuickRectangle")); // and what it inherits
    EXPECT_FALSE(ObjectTree::isOfClass(panel, u"Control"));
    EXPECT_FALSE(ObjectTree::isOfClass(panel, u"ControlPanel_QML"));
    EXPECT_EQ(ObjectTree::find(QStringLiteral("panelWin/ControlPanel")), panel);
    EXPECT_EQ(ObjectTree::find(QStringLiteral("ControlPanel[speed=3]")), panel);
    const QString t = text(QStringLiteral("object_tree"),
                           { { QStringLiteral("className"), QStringLiteral("ControlPanel") } });
    EXPECT_TRUE(t.contains(QStringLiteral("#panel"))) << t.toStdString();
}

TEST_F(GuiTest, QuickScreenshot)
{
    const auto grabbed = Gui::grabWindow(quick.get());
    ASSERT_TRUE(grabbed) << grabbed.error().message.toStdString();
    const QImage &img = *grabbed;
    const qreal dpr = quick->devicePixelRatio();
    EXPECT_EQ(img.pixelColor(int(20 * dpr), int(20 * dpr)), QColor(Qt::red));

    const QJsonObject r = call(QStringLiteral("window_screenshot"),
                               { { QStringLiteral("object"), QStringLiteral("box") } });
    EXPECT_FALSE(r.value(QStringLiteral("isError")).toBool());
    EXPECT_TRUE(resultText(r).contains(QStringLiteral("100x50")));
}

TEST_F(GuiTest, AQuickItemsScreenshotIsCutByClipAndByTheWindow)
{
    // The window is 300 wide (design 0066).
    QQmlComponent component(&engine);
    component.setData(R"(
        import QtQuick
        Item {
            Rectangle { objectName: "pastTheEdge"; x: 250; y: 10; width: 100; height: 20; color: "blue" }
            Item {
                objectName: "clipper"; clip: true; x: 10; y: 160; width: 20; height: 20
                Rectangle { objectName: "clippedRect"; width: 40; height: 20; color: "green" }
            }
        })",
                      QUrl());
    std::unique_ptr<QQuickItem> extra(qobject_cast<QQuickItem *>(component.create()));
    ASSERT_TRUE(extra) << component.errorString().toStdString();
    extra->setParentItem(quick->contentItem());

    const QString edge = text(QStringLiteral("window_screenshot"),
                              { { QStringLiteral("object"), QStringLiteral("pastTheEdge") } });
    EXPECT_TRUE(edge.contains(QStringLiteral("50x20 px"))) << edge.toStdString();
    EXPECT_TRUE(edge.contains(
            QStringLiteral("Only 50% of it is visible, clipped by the window's edge")))
            << edge.toStdString();
    const QString clipped = text(QStringLiteral("window_screenshot"),
                                 { { QStringLiteral("object"), QStringLiteral("clippedRect") } });
    EXPECT_TRUE(clipped.contains(
            QStringLiteral("Only 50% of it is visible, clipped by ")
            + ObjectTree::idFor(extra->findChild<QObject *>(QStringLiteral("clipper")))))
            << clipped.toStdString();
}

TEST_F(GuiTest, QuickClickReportsDelivery)
{
    const QString t = text(QStringLiteral("input_click"),
                           { { QStringLiteral("object"), QStringLiteral("boxArea") },
                             { QStringLiteral("settleMs"), 0 } });
    EXPECT_EQ(quick->property("clicks").toInt(), 1);
    EXPECT_TRUE(
            t.contains(QStringLiteral("press, release: ")
                       + ObjectTree::idFor(quick->findChild<QObject *>(QStringLiteral("boxArea")))))
            << t.toStdString();
    EXPECT_FALSE(t.contains(QStringLiteral("did not reach"))) << t.toStdString();
}

TEST_F(GuiTest, QmlEvalAndSourceLines)
{
    QQmlComponent component(&engine);
    component.setData("import QtQuick\nItem { id: root; property int answer: 42\n"
                      "  Rectangle { id: inner; objectName: 'innerRect'; width: 30 } }",
                      QUrl(QStringLiteral("qrc:/test/EvalTest.qml")));
    const std::unique_ptr<QObject> root(component.create());
    ASSERT_TRUE(root) << component.errorString().toStdString();
    qobject_cast<QQuickItem *>(root.get())->setParentItem(quick->contentItem());
    const QJsonObject target{ { QStringLiteral("object"), QStringLiteral("innerRect") } };
    const auto eval = [&](const QString &expression, int timeoutMs = 2000) {
        QJsonObject args = target;
        args.insert(QStringLiteral("expression"), expression);
        args.insert(QStringLiteral("timeoutMs"), timeoutMs);
        return call(QStringLiteral("qml_eval"), args);
    };

    const auto value = [](const QJsonObject &result) {
        return result.value(QStringLiteral("structuredContent"))
                .toObject()
                .value(QStringLiteral("value"));
    };
    EXPECT_EQ(value(eval(QStringLiteral("root.answer + inner.width"))), QJsonValue(72));
    EXPECT_EQ(value(eval(QStringLiteral("({a: 1, b: [true]})"))),
              QJsonValue(QJsonObject{ { QStringLiteral("a"), 1 },
                                      { QStringLiteral("b"), QJsonArray{ true } } }));
    const QJsonObject undefined = eval(QStringLiteral("undefined"));
    EXPECT_EQ(value(undefined), QJsonValue(QStringLiteral("undefined")));
    EXPECT_TRUE(undefined.value(QStringLiteral("structuredContent"))
                        .toObject()
                        .value(QStringLiteral("undefined"))
                        .toBool());
    const QJsonObject bad = eval(QStringLiteral("nosuch.x"));
    EXPECT_TRUE(bad.value(QStringLiteral("isError")).toBool());
    EXPECT_TRUE(resultText(bad).contains(QStringLiteral("nosuch")))
            << resultText(bad).toStdString();

    // Assignments change the application.
    eval(QStringLiteral("root.answer = 7"));
    EXPECT_EQ(root->property("answer").toInt(), 7);

    // A runaway loop is interrupted, and the engine works afterwards.
    const QJsonObject loop = eval(QStringLiteral("(function() { while (true) {} })()"), 200);
    EXPECT_TRUE(resultText(loop).contains(QStringLiteral("Interrupted after")))
            << resultText(loop).toStdString();
    EXPECT_EQ(value(eval(QStringLiteral("1 + 1"))), QJsonValue(2));

    // Not a QML object.
    EXPECT_TRUE(text(QStringLiteral("qml_eval"),
                     { { QStringLiteral("object"), QStringLiteral("form") },
                       { QStringLiteral("expression"), QStringLiteral("1") } })
                        .contains(QStringLiteral("not created by QML")));

    // object_inspect says where it was declared.
    const QString inspected = text(QStringLiteral("object_inspect"),
                                   { { QStringLiteral("object"), QStringLiteral("innerRect") },
                                     { QStringLiteral("methods"), false } });
    EXPECT_TRUE(inspected.contains(QStringLiteral("qml: qrc:/test/EvalTest.qml, id: inner")))
            << inspected.toStdString();
}

TEST_F(GuiTest, QmlEvalRefusesAnObjectOfAnotherThread)
{
    // Its bindings and properties belong to that thread: evaluating here would race it.
    QQmlComponent component(&engine);
    component.setData("import QtQml\nQtObject { objectName: 'farQml'; property int n: 1 }",
                      QUrl(QStringLiteral("qrc:/test/FarQml.qml")));
    QObject *far = component.create();
    ASSERT_TRUE(far) << component.errorString().toStdString();
    QThread thread;
    thread.start();
    far->moveToThread(&thread);
    const QPointer<QObject> exposed(far);
    ObjectTree::addRootsProvider(QStringLiteral("test-far-qml"), [exposed] {
        return exposed ? QObjectList{ exposed.data() } : QObjectList{ };
    });
    const QJsonObject r = call(QStringLiteral("qml_eval"),
                               { { QStringLiteral("object"), QStringLiteral("farQml") },
                                 { QStringLiteral("expression"), QStringLiteral("n = 2") } });
    EXPECT_TRUE(r.value(QStringLiteral("isError")).toBool()) << resultText(r).toStdString();
    EXPECT_TRUE(resultText(r).contains(QStringLiteral("main thread")))
            << resultText(r).toStdString();
    ObjectTree::addRootsProvider(QStringLiteral("test-far-qml"), [] { return QObjectList{ }; });
    thread.quit();
    thread.wait();
    EXPECT_EQ(far->property("n").toInt(), 1);
    delete far;
}

TEST_F(GuiTest, QmlEvalSeesTheImportsOfATypesOwnFile)
{
    // qmlContext() of a type's root is the context of the file that declares it: its own
    // file's ids and imports (a singleton, a relative directory) are in a context of their own.
    static QObject settings;
    settings.setObjectName(QStringLiteral("evalSettings"));
    static const int registered =
            qmlRegisterSingletonInstance("Sonde.Test.Eval", 1, 0, "EvalSettings", &settings);
    Q_UNUSED(registered)
    const QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    // Canonical: Qt refuses a file whose path differs from it ("File name case mismatch").
    const QDir base(QFileInfo(dir.path()).canonicalFilePath());
    ASSERT_TRUE(base.mkpath(QStringLiteral("components")));
    ASSERT_TRUE(base.mkpath(QStringLiteral("shared")));
    const auto write = [&base](const QString &fileName, const QByteArray &text) {
        QFile f(base.filePath(fileName));
        ASSERT_TRUE(f.open(QIODevice::WriteOnly));
        f.write(text);
    };
    write(QStringLiteral("shared/Tag.qml"), "import QtQml\nQtObject { }\n");
    write(QStringLiteral("components/Panel.qml"),
          "import QtQuick\nimport Sonde.Test.Eval\nimport \"../shared\"\n"
          "Item { id: panelRoot; property int speed: 3\n"
          "  Repeater { model: 1; Item { objectName: 'evalDelegate' } } }\n");
    write(QStringLiteral("components/Leaf.qml"),
          "import QtQuick\nimport Sonde.Test.Eval\nItem { }\n");
    write(QStringLiteral("Outer.qml"),
          "import QtQuick\nimport \"components\"\n"
          "Item { id: outerRoot\n"
          "  Panel { id: thePanel; objectName: 'evalPanel' }\n"
          "  Item { objectName: 'evalNoId' }\n"
          "  Leaf { objectName: 'evalLeaf' } }\n");
    QQmlComponent component(&engine,
                            QUrl::fromLocalFile(base.filePath(QStringLiteral("Outer.qml"))));
    const std::unique_ptr<QObject> root(component.create());
    ASSERT_TRUE(root) << component.errorString().toStdString();
    qobject_cast<QQuickItem *>(root.get())->setParentItem(quick->contentItem());
    const auto eval = [this](const QString &object, const QString &expression) {
        return call(QStringLiteral("qml_eval"),
                    { { QStringLiteral("object"), object },
                      { QStringLiteral("expression"), expression } });
    };
    const auto value = [&eval](const QString &object, const QString &expression) {
        const QJsonObject r = eval(object, expression);
        EXPECT_FALSE(r.value(QStringLiteral("isError")).toBool())
                << expression.toStdString() << ": " << resultText(r).toStdString();
        return r.value(QStringLiteral("structuredContent"))
                .toObject()
                .value(QStringLiteral("value"));
    };

    const QString panel = QStringLiteral("evalPanel");
    EXPECT_EQ(value(panel, QStringLiteral("EvalSettings.objectName")),
              QJsonValue(QStringLiteral("evalSettings"))); // imported by Panel.qml only
    EXPECT_EQ(value(panel, QStringLiteral("Tag !== undefined")),
              QJsonValue(true)); // a relative import of Panel.qml
    EXPECT_EQ(value(panel, QStringLiteral("panelRoot.speed + speed")), QJsonValue(6));
    EXPECT_EQ(value(panel, QStringLiteral("thePanel.speed")), QJsonValue(3)); // Outer.qml's id
    EXPECT_EQ(value(panel, QStringLiteral("outerRoot.children.length")), QJsonValue(3));
    // Inside the file, its imports were in scope already, and still are.
    EXPECT_EQ(value(QStringLiteral("evalDelegate"), QStringLiteral("EvalSettings.objectName")),
              QJsonValue(QStringLiteral("evalSettings")));

    // A root with nothing declared in its file: Qt offers no way to its file's context.
    const QJsonObject leaf = eval(QStringLiteral("evalLeaf"), QStringLiteral("EvalSettings"));
    EXPECT_TRUE(leaf.value(QStringLiteral("isError")).toBool());
    EXPECT_TRUE(resultText(leaf).contains(QStringLiteral("EvalSettings is not defined")))
            << resultText(leaf).toStdString();
    EXPECT_TRUE(resultText(leaf).contains(QStringLiteral("ui_open")))
            << resultText(leaf).toStdString();

    // An objectName isn't an id: the error says which id to write, or that there is none.
    const QJsonObject byName = eval(QStringLiteral("evalLeaf"), QStringLiteral("evalPanel.speed"));
    EXPECT_TRUE(byName.value(QStringLiteral("isError")).toBool());
    EXPECT_TRUE(resultText(byName).contains(QStringLiteral("here its id is thePanel.")))
            << resultText(byName).toStdString();
    const QJsonObject noId = eval(QStringLiteral("evalLeaf"), QStringLiteral("evalNoId.width"));
    EXPECT_TRUE(resultText(noId).contains(QStringLiteral("no id here: give it as 'object'")))
            << resultText(noId).toStdString();
    EXPECT_FALSE(resultText(leaf).contains(QStringLiteral("objectName")))
            << resultText(leaf).toStdString();

    // Design 0092: a name neither file has isn't run again in the other: what the expression
    // did before the error is done once.
    const QJsonObject twice = eval(panel, QStringLiteral("speed = speed + 1, noSuchNameAnywhere"));
    EXPECT_TRUE(twice.value(QStringLiteral("isError")).toBool()) << resultText(twice).toStdString();
    EXPECT_EQ(value(panel, QStringLiteral("speed")), QJsonValue(4));
}

TEST_F(GuiTest, StateRecordFollowsAPathThroughItems)
{
    // Design 0042: a path that starts at a label and goes up to the item that moves
    // (label.parent.x) changes when x does, not when the label's parent does: the change is
    // heard at every step, not only the first.
    QQmlComponent component(&engine);
    component.setData("import QtQuick\nItem { objectName: 'mover'; width: 100; height: 20\n"
                      "  Text { objectName: 'moverLabel'; text: 'A320 4' } }",
                      QUrl());
    const std::unique_ptr<QObject> root(component.create());
    ASSERT_TRUE(root) << component.errorString().toStdString();
    auto *mover = qobject_cast<QQuickItem *>(root.get());
    mover->setParentItem(quick->contentItem());
    QTimer step;
    QObject::connect(&step, &QTimer::timeout, mover, [mover] { mover->setX(mover->x() + 1); });
    step.start(20);
    const QJsonObject r =
            call(QStringLiteral("state_record"),
                 { { QStringLiteral("objects"),
                     QJsonObject{ { QStringLiteral("l"), QStringLiteral("moverLabel") } } },
                   { QStringLiteral("series"), QJsonArray{ QStringLiteral("l.parent.x") } },
                   { QStringLiteral("durationMs"), 500 } })
                    .value(QStringLiteral("structuredContent"))
                    .toObject();
    step.stop();
    const QJsonObject series = r.value(QStringLiteral("series")).toArray().at(0).toObject();
    EXPECT_GE(series.value(QStringLiteral("changes")).toInt(), 10)
            << QJsonDocument(r).toJson().toStdString();
    EXPECT_EQ(series.value(QStringLiteral("medianStep")).toDouble(), 1.0);
}

TEST_F(GuiTest, JavaScriptValuesReadAsWhatTheyHold)
{
    QQmlComponent component(&engine);
    component.setData("import QtQuick\nItem { objectName: 'jsHolder'\n"
                      "  property var list: [1, 'two', {a: 3}]\n"
                      "  property var record: ({name: 'x', n: 2})\n"
                      "  property var fn: function() { return 1 } }",
                      QUrl());
    const std::unique_ptr<QObject> root(component.create());
    ASSERT_TRUE(root) << component.errorString().toStdString();
    qobject_cast<QQuickItem *>(root.get())->setParentItem(quick->contentItem());

    const QString inspected = text(QStringLiteral("object_inspect"),
                                   { { QStringLiteral("object"), QStringLiteral("jsHolder") },
                                     { QStringLiteral("methods"), false } });
    EXPECT_TRUE(inspected.contains(QStringLiteral("list: QVariant = [1,\"two\",{\"a\":3}]")))
            << inspected.toStdString();
    EXPECT_TRUE(inspected.contains(QStringLiteral("record: QVariant = {\"n\":2,\"name\":\"x\"}")))
            << inspected.toStdString();
    EXPECT_TRUE(inspected.contains(QStringLiteral("fn: QVariant = \"<function>\"")))
            << inspected.toStdString();
}

/// @brief A Flickable filling the Quick window, over a MouseArea that counts clicks.
class FlickTest : public GuiTest
{
protected:
    /// @brief Adds the Flickable to the Quick window.
    void SetUp() override
    {
        GuiTest::SetUp();
        QQmlComponent component(&engine);
        component.setData("import QtQuick\n"
                          "Flickable { objectName: 'flick'; width: 300; height: 200\n"
                          "  contentHeight: 4000\n"
                          "  MouseArea { objectName: 'pad'; width: 300; height: 4000\n"
                          "    property int clicks: 0; onClicked: clicks++ } }",
                          QUrl());
        item.reset(qobject_cast<QQuickItem *>(component.create()));
        ASSERT_NE(item, nullptr) << component.errorString().toStdString();
        item->setParentItem(quick->contentItem());
        pad = item->findChild<QObject *>(QStringLiteral("pad"));
    }

    /// @brief Destroys the Flickable before the window.
    void TearDown() override
    {
        item.reset();
        GuiTest::TearDown();
    }

    /// @brief Scrolls the Flickable down by @p notches, with @p settleMs.
    QString scroll(int notches, int settleMs)
    {
        return text(QStringLiteral("input_scroll"),
                    { { QStringLiteral("object"), QStringLiteral("flick") },
                      { QStringLiteral("deltaY"), notches },
                      { QStringLiteral("settleMs"), settleMs } });
    }

    /// @brief Clicks the middle of the Quick window.
    QString click()
    {
        return text(QStringLiteral("input_click"),
                    { { QStringLiteral("window"), QStringLiteral("Quick Window") },
                      { QStringLiteral("x"), 150 },
                      { QStringLiteral("y"), 100 } });
    }

    std::unique_ptr<QQuickItem> item; ///< The Flickable.
    QObject *pad = nullptr; ///< The MouseArea in it.
};

TEST_F(FlickTest, InputWaitsForScrollingToStop)
{
    const QString scrolled = scroll(3, 100);
    EXPECT_FALSE(item->property("moving").toBool()) << scrolled.toStdString();
    EXPECT_GT(item->property("contentY").toDouble(), 0) << scrolled.toStdString();
    EXPECT_FALSE(scrolled.contains(QStringLiteral("Still scrolling"))) << scrolled.toStdString();

    // The view is still, so the press reaches the MouseArea.
    const QString clicked = click();
    EXPECT_EQ(pad->property("clicks").toInt(), 1) << clicked.toStdString();
    EXPECT_FALSE(clicked.contains(QStringLiteral("while it was scrolling")))
            << clicked.toStdString();
}

TEST_F(FlickTest, AStillWaitWaitsForScrollingToStop)
{
    // state_wait's "still" settles as an input does: then until no view scrolls (design 0179).
    scroll(3, 0); // replies at once, while the view still moves
    if (!item->property("moving").toBool())
        GTEST_SKIP() << "This Qt doesn't animate wheel scrolling";
    const QString waited =
            resultText(call(QStringLiteral("state_wait"), { { QStringLiteral("still"), true } }));
    EXPECT_FALSE(item->property("moving").toBool()) << waited.toStdString();
    EXPECT_TRUE(waited.contains(QStringLiteral("ms for scrolling to stop.")))
            << waited.toStdString();
}

TEST_F(FlickTest, SaysWhenAPressOnlyStoppedTheView)
{
    // settleMs 0 replies at once, while the view is still moving, and says so.
    const QString scrolled = scroll(3, 0);
    if (!item->property("moving").toBool())
        GTEST_SKIP() << "This Qt doesn't animate wheel scrolling";
    const QString flick = ObjectTree::describeBrief(item.get());
    EXPECT_TRUE(scrolled.contains(QStringLiteral("Still scrolling: ") + flick))
            << scrolled.toStdString();

    const QString stopped = click();
    EXPECT_TRUE(stopped.contains(QStringLiteral("The press landed on ") + flick))
            << stopped.toStdString();
    EXPECT_EQ(pad->property("clicks").toInt(), 0) << stopped.toStdString();

    const QString clicked = click();
    EXPECT_EQ(pad->property("clicks").toInt(), 1) << clicked.toStdString();
}

TEST_F(GuiTest, NearestAncestorFollowsTheVisualParent)
{
    // Design 0050: '^' goes up the tree object_tree shows, a Qt Quick item's visual parent,
    // and '[coordinate]' skips an item whose coordinate isn't set.
    QQmlComponent component(&engine);
    component.setData(R"(
        import QtQuick
        Window {
            objectName: "ancestorWindow"
            width: 200; height: 200; visible: true
            Item {
                objectName: "plane"
                property var coordinate: ({ latitude: 64.1, longitude: -21.9 })
                Item {
                    objectName: "labelHolder"
                    property var coordinate            // declared, never set
                    Text { objectName: "altitudeLabel"; text: "FL350" }
                }
            }
            Item {
                id: elsewhere
                objectName: "elsewhere"
                property var coordinate: "elsewhere"
            }
            Item {
                objectName: "planeTwo"
                property var coordinate: "planeTwo"
                // Shown under 'elsewhere', though declared (and owned) here.
                Text { objectName: "movedLabel"; text: "FL200"; parent: elsewhere }
            }
        }
    )",
                      QUrl());
    std::unique_ptr<QObject> window(component.create());
    ASSERT_TRUE(window) << component.errorString().toStdString();
    auto *plane = window->findChild<QObject *>(QStringLiteral("plane"));
    auto *elsewhere = window->findChild<QObject *>(QStringLiteral("elsewhere"));
    ASSERT_TRUE(plane && elsewhere);

    const auto found = [](const QString &spec) {
        const auto o = ObjectTree::find(spec);
        return o ? *o : nullptr;
    };
    EXPECT_EQ(found(QStringLiteral("#altitudeLabel/^[coordinate]")), plane);
    EXPECT_EQ(found(QStringLiteral("#movedLabel/^[coordinate]")), elsewhere);
    // object_inspect takes it like any spec.
    const QString t =
            text(QStringLiteral("object_inspect"),
                 { { QStringLiteral("object"), QStringLiteral("#altitudeLabel/^[coordinate]") },
                   { QStringLiteral("filter"), QStringLiteral("coordinate") } });
    EXPECT_TRUE(t.contains(QStringLiteral("64.1"))) << t.toStdString();
}

TEST_F(FlickTest, ScrollSaysWhatTheFlickableMoved)
{
    // A Flickable's content position, as a scroll bar's value is (design 0099).
    const QString t = scroll(2, 300);
    const double y = item->property("contentY").toDouble();
    ASSERT_GT(y, 0) << t.toStdString();
    EXPECT_TRUE(
            t.contains(ObjectTree::describeBrief(item.get()) + QStringLiteral(": contentY 0 -> ")))
            << t.toStdString();
}

namespace {

/// @brief The item @p view holds at @p index (its itemAtIndex()), or nullptr.
QQuickItem *heldAt(QObject *view, int index)
{
    QQuickItem *held = nullptr;
    QMetaObject::invokeMethod(view, "itemAtIndex", Q_RETURN_ARG(QQuickItem *, held),
                              Q_ARG(int, index));
    return held;
}

} // namespace

/// @brief Delegates a Qt Quick view let go (design 0108).
class ReleasedDelegateTest : public GuiTest
{
protected:
    /// @brief Creates the window @p qml declares, and waits until it is exposed.
    QObject *open(const char *qml)
    {
        QQmlComponent component(&engine);
        component.setData(qml, QUrl());
        scene.reset(component.create());
        EXPECT_TRUE(scene) << component.errorString().toStdString();
        if (scene) {
            EXPECT_TRUE(QTest::qWaitForWindowExposed(qobject_cast<QWindow *>(scene.get())));
        }
        return scene.get();
    }
    /// @brief The items named @p objectName in the window, found through parent items: a
    ///        delegate's QObject parent isn't in the window.
    QList<QQuickItem *> allNamed(const QString &objectName) const
    {
        QList<QQuickItem *> found;
        QList<QQuickItem *> pending{ qobject_cast<QQuickWindow *>(scene.get())->contentItem() };
        while (!pending.isEmpty()) {
            QQuickItem *at = pending.takeFirst();
            if (at->objectName() == objectName)
                found << at;
            pending << at->childItems();
        }
        return found;
    }
    /// @brief The first item named @p objectName in the window, or nullptr.
    QQuickItem *named(const QString &objectName) const
    {
        const QList<QQuickItem *> found = allNamed(objectName);
        return found.isEmpty() ? nullptr : found.first();
    }

    std::unique_ptr<QObject> scene; ///< The window under test.
};

TEST_F(ReleasedDelegateTest, ARemovedRowOfAReusingListIsHiddenAndRefused)
{
    ASSERT_TRUE(open(R"(
        import QtQuick
        Window {
            width: 200; height: 200; visible: true
            function removeFirst() { rowsModel.remove(0) }
            ListView {
                objectName: "rows"; anchors.fill: parent; reuseItems: true
                header: Item { objectName: "top"; width: 200; height: 10 }
                footer: Item { objectName: "bottom"; width: 200; height: 10 }
                section.property: "kind"
                section.delegate: Item { objectName: "kind-" + section; width: 200; height: 10 }
                model: ListModel {
                    id: rowsModel
                    ListElement { name: "r0"; kind: "a" }
                    ListElement { name: "r1"; kind: "a" }
                    ListElement { name: "r2"; kind: "a" }
                }
                delegate: Rectangle {
                    required property string name
                    objectName: name; width: 200; height: 30
                    Text { objectName: name + "-text"; text: parent.name }
                }
            }
        }
    )"));
    QObject *view = named(QStringLiteral("rows"));
    QQuickItem *r0 = named(QStringLiteral("r0"));
    QQuickItem *r1 = named(QStringLiteral("r1"));
    ASSERT_TRUE(view && r0 && r1);
    EXPECT_TRUE(ObjectTree::hiddenReason(r0).isEmpty());

    QMetaObject::invokeMethod(scene.get(), "removeFirst");
    // The view lays out its rows again when it next polishes.
    ASSERT_TRUE(QTest::qWaitFor([&] { return heldAt(view, 0) == r1; }));
    ASSERT_EQ(named(QStringLiteral("r0")), r0); // pooled, not destroyed
    EXPECT_TRUE(r0->isVisible()); // Qt culls it, and leaves it visible
    EXPECT_EQ(ObjectTree::hiddenReason(r0), QStringLiteral("released by its view"));
    EXPECT_TRUE(ObjectTree::hiddenReason(r1).isEmpty());
    // The view's own items aren't delegates of a row.
    for (const char *own : { "top", "bottom", "kind-a" }) {
        QQuickItem *ownItem = named(QString::fromLatin1(own));
        ASSERT_TRUE(ownItem) << own;
        EXPECT_TRUE(ObjectTree::hiddenReason(ownItem).isEmpty()) << own;
    }

    // object_tree leaves it out and names it in the note.
    const QString t = text(QStringLiteral("object_tree"),
                           { { QStringLiteral("root"), QStringLiteral("rows") } });
    const QString tree = t.left(t.indexOf(QStringLiteral("hidden subtree(s) omitted")));
    EXPECT_TRUE(tree.contains(QStringLiteral("#r1"))) << t.toStdString();
    EXPECT_FALSE(tree.contains(QStringLiteral("#r0"))) << t.toStdString();
    EXPECT_TRUE(
            t.contains(ObjectTree::describeBrief(r0) + QStringLiteral(" (released by its view)")))
            << t.toStdString();
    const QString all = text(QStringLiteral("object_tree"),
                             { { QStringLiteral("root"), QStringLiteral("rows") },
                               { QStringLiteral("visibleOnly"), false } });
    EXPECT_TRUE(all.contains(QStringLiteral("#r0 (released by its view)"))) << all.toStdString();

    // Input refuses it, and what is inside it, naming the delegate.
    const auto geometry = Gui::objectGeometry(r0);
    ASSERT_FALSE(geometry);
    EXPECT_TRUE(geometry.error().message.contains(QStringLiteral("released by its view")));
    const auto inside = Gui::objectGeometry(named(QStringLiteral("r0-text")));
    ASSERT_FALSE(inside);
    EXPECT_TRUE(inside.error().message.startsWith(ObjectTree::describeBrief(r0)))
            << inside.error().message.toStdString();
    EXPECT_TRUE(fails(QStringLiteral("input_click"),
                      { { QStringLiteral("object"), QStringLiteral("r0") } }));
    EXPECT_TRUE(Gui::objectGeometry(r1));

    // What is at the row's place is the live row, not the pooled one over it.
    const QPointF centre = r1->mapToScene(QPointF(r1->width() / 2, r1->height() / 2));
    QObject *hit = Gui::objectAt(qobject_cast<QWindow *>(scene.get()), centre);
    EXPECT_TRUE(hit == r1 || (hit && r1->isAncestorOf(qobject_cast<QQuickItem *>(hit))))
            << ObjectTree::describe(hit).toStdString();
}

TEST_F(ReleasedDelegateTest, ARowInItsRemoveTransitionIsReleased)
{
    ASSERT_TRUE(open(R"(
        import QtQuick
        Window {
            width: 200; height: 200; visible: true
            function removeFirst() { rowsModel.remove(0) }
            ListView {
                objectName: "rows"; anchors.fill: parent
                model: ListModel { id: rowsModel; ListElement { name: "a0" } ListElement { name: "a1" } }
                delegate: Rectangle { required property string name; objectName: name; width: 200; height: 30 }
                remove: Transition { NumberAnimation { property: "opacity"; to: 0; duration: 600000 } }
            }
        }
    )"));
    QObject *view = named(QStringLiteral("rows"));
    QQuickItem *a0 = named(QStringLiteral("a0"));
    QQuickItem *a1 = named(QStringLiteral("a1"));
    ASSERT_TRUE(view && a0 && a1);
    QMetaObject::invokeMethod(scene.get(), "removeFirst");
    ASSERT_TRUE(QTest::qWaitFor([&] { return heldAt(view, 0) == a1; }));
    ASSERT_EQ(named(QStringLiteral("a0")), a0); // still fading out
    EXPECT_EQ(ObjectTree::hiddenReason(a0), QStringLiteral("released by its view"));
    EXPECT_TRUE(ObjectTree::hiddenReason(a1).isEmpty());
}

TEST_F(ReleasedDelegateTest, ARowPooledOutOfViewIsReleasedThoughItKeepsItsIndex)
{
    ASSERT_TRUE(open(R"(
        import QtQuick
        Window {
            width: 200; height: 200; visible: true
            ListView {
                objectName: "rows"; width: 200; height: 200; reuseItems: true; cacheBuffer: 0
                model: 50
                delegate: Rectangle { required property int index; objectName: "row-" + index; width: 200; height: 40 }
            }
        }
    )"));
    QObject *view = named(QStringLiteral("rows"));
    const QQuickItem *third = named(QStringLiteral("row-2"));
    ASSERT_TRUE(view && third && heldAt(view, 2) == third);
    // Rows leave the view as it shrinks, and no other row needs their delegates, so they
    // wait in the pool with their old data, index and all.
    view->setProperty("height", 40);
    ASSERT_TRUE(QTest::qWaitFor([&] { return heldAt(view, 2) == nullptr; }));
    ASSERT_EQ(named(QStringLiteral("row-2")), third);
    EXPECT_EQ(third->property("index").toInt(), 2);
    EXPECT_EQ(ObjectTree::hiddenReason(third), QStringLiteral("released by its view"));
    EXPECT_TRUE(ObjectTree::hiddenReason(heldAt(view, 0)).isEmpty());
}

TEST_F(ReleasedDelegateTest, ACellATablePooledIsReleased)
{
    ASSERT_TRUE(open(R"(
        import QtQuick
        import Qt.labs.qmlmodels
        Window {
            width: 200; height: 200; visible: true
            TableView {
                objectName: "table"; width: 200; height: 200
                model: TableModel {
                    TableModelColumn { display: "a" }
                    rows: Array.from({ length: 50 }, (_, i) => ({ a: "a" + i }))
                }
                delegate: Rectangle { required property int row; objectName: "cell-" + row; implicitWidth: 200; implicitHeight: 40 }
            }
        }
    )"));
    QObject *table = named(QStringLiteral("table"));
    const QQuickItem *third = named(QStringLiteral("cell-2"));
    ASSERT_TRUE(table && third);
    const auto cellAt = [table](int row) {
        QQuickItem *held = nullptr;
        QMetaObject::invokeMethod(table, "itemAtCell", Q_RETURN_ARG(QQuickItem *, held),
                                  Q_ARG(QPoint, QPoint(0, row)));
        return held;
    };
    ASSERT_EQ(cellAt(2), third);
    // As for a list: rows leave as the table shrinks, and their cells wait in the pool.
    table->setProperty("height", 40);
    ASSERT_TRUE(QTest::qWaitFor([&] { return cellAt(2) == nullptr; }));
    ASSERT_EQ(named(QStringLiteral("cell-2")), third);
    EXPECT_EQ(ObjectTree::hiddenReason(third), QStringLiteral("released by its view"));
    EXPECT_TRUE(ObjectTree::hiddenReason(cellAt(0)).isEmpty());
}

TEST_F(ReleasedDelegateTest, ADelegateReadingItsRoleFromTheContextIsReleasedToo)
{
    // Without required properties, the delegate's model item is in its context, with its
    // index: the case the field test met.
    ASSERT_TRUE(open(R"(
        import QtQuick
        Window {
            width: 200; height: 200; visible: true
            function removeFirst() { rowsModel.remove(0) }
            ListView {
                objectName: "rows"; anchors.fill: parent; reuseItems: true
                model: ListModel { id: rowsModel; ListElement { name: "c0" } ListElement { name: "c1" } }
                delegate: Rectangle { objectName: name; width: 200; height: 30 }
            }
        }
    )"));
    QObject *view = named(QStringLiteral("rows"));
    const QQuickItem *c0 = named(QStringLiteral("c0"));
    QQuickItem *c1 = named(QStringLiteral("c1"));
    ASSERT_TRUE(view && c0 && c1);
    QMetaObject::invokeMethod(scene.get(), "removeFirst");
    ASSERT_TRUE(QTest::qWaitFor([&] { return heldAt(view, 0) == c1; }));
    EXPECT_EQ(ObjectTree::hiddenReason(c0), QStringLiteral("released by its view"));
    EXPECT_TRUE(ObjectTree::hiddenReason(c1).isEmpty());
}

namespace {

/// @brief The messages Qt logged about a text with no JavaScript engine.
int &noEngineWarnings()
{
    static int count = 0;
    return count;
}

/// @brief Counts such a message; drops the others.
void countNoEngineWarnings(QtMsgType /*type*/, const QMessageLogContext & /*context*/,
                           const QString &message)
{
    if (message.contains(QStringLiteral("no JS engine")))
        ++noEngineWarnings();
}

} // namespace

TEST_F(GuiTest, ReadingEveryPropertyMakesQtLogNothingAboutFontInfo)
{
    // The text inside a control's label is made by Qt, with no engine, and Qt logs a warning
    // when its fontInfo is read: the application's log had one for most inputs.
    QQmlComponent component(&engine);
    component.setData("import QtQuick.Controls.Fusion\nButton { objectName: 'fontButton'; "
                      "text: 'Go' }",
                      QUrl());
    if (component.isError())
        GTEST_SKIP() << "QtQuick.Controls.Fusion is not installed";
    const std::unique_ptr<QObject> root(component.create());
    ASSERT_TRUE(root) << component.errorString().toStdString();
    auto *item = qobject_cast<QQuickItem *>(root.get());
    ASSERT_NE(item, nullptr);
    item->setParentItem(quick->contentItem());
    const QObject *plain = nullptr;
    QObjectList queue{ item };
    for (qsizetype i = 0; i < queue.size(); ++i) {
        const QObject *o = queue.at(i);
        if (o->inherits("QQuickText") && !qjsEngine(o))
            plain = o;
        queue += ObjectTree::children(queue.at(i));
    }
    ASSERT_NE(plain, nullptr) << "no text without an engine: this tests nothing";

    noEngineWarnings() = 0;
    const QtMessageHandler before = qInstallMessageHandler(countNoEngineWarnings);
    EXPECT_FALSE(plain->property("fontInfo").isNull());
    const int direct = noEngineWarnings();
    call(QStringLiteral("state_snapshot"),
         { { QStringLiteral("root"), QStringLiteral("fontButton") } });
    const QString inspected = text(QStringLiteral("object_inspect"),
                                   { { QStringLiteral("object"), ObjectTree::idFor(plain) } });
    qInstallMessageHandler(before);
    EXPECT_EQ(direct, 1);
    EXPECT_EQ(noEngineWarnings(), direct);
    EXPECT_TRUE(inspected.contains(QStringLiteral("fontInfo: QJSValue")))
            << inspected.toStdString();
}
