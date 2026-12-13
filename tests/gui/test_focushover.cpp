// Focus followed to where it really is, focus events, and hover in the pointer tools'
// replies (design 0053).

#include "guifixture.h"

#include <sonde/objecttree.h>

#include <QtCore/QJsonArray>
#include <QtGui/QPainter>
#include <QtQml/QQmlComponent>
#include <QtQuick/QQuickItem>
#include <QtWidgets/QGraphicsProxyWidget>
#include <QtWidgets/QGraphicsScene>
#include <QtWidgets/QGraphicsView>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QMenu>

#include <memory>

using namespace Sonde;
using namespace SondeTest;

namespace {

/// @brief An item that reacts to hover, as a map label would, and counts the hover events
///        it gets, so a test can check the replies against what was delivered (design 0070).
class HoverSpot : public QGraphicsItem
{
public:
    HoverSpot() { setAcceptHoverEvents(true); }
    /// @brief A 30 x 30 square around its position.
    QRectF boundingRect() const override { return { -15, -15, 30, 30 }; }
    /// @brief Draws it.
    void paint(QPainter *painter, const QStyleOptionGraphicsItem * /*option*/,
               QWidget * /*widget*/) override
    {
        painter->drawRect(boundingRect());
    }

    int enters = 0; ///< Hover enters delivered.
    int leaves = 0; ///< Hover leaves delivered.

protected:
    /// @brief Counts it.
    void hoverEnterEvent(QGraphicsSceneHoverEvent *event) override
    {
        ++enters;
        QGraphicsItem::hoverEnterEvent(event);
    }
    /// @brief Counts it.
    void hoverLeaveEvent(QGraphicsSceneHoverEvent *event) override
    {
        ++leaves;
        QGraphicsItem::hoverLeaveEvent(event);
    }
};

/// @brief A view of a scene with two proxied line edits and an item that reacts to hover.
class FocusHoverTest : public GuiTest
{
protected:
    /// @brief Builds and shows the scene, and makes its window the active one.
    void SetUp() override
    {
        GuiTest::SetUp();
        scene = std::make_unique<QGraphicsScene>(0, 0, 400, 300);
        first = new QLineEdit;
        first->setObjectName(QStringLiteral("firstEditor"));
        scene->addWidget(first)->setPos(20, 20);
        second = new QLineEdit;
        second->setObjectName(QStringLiteral("secondEditor"));
        scene->addWidget(second)->setPos(20, 80);
        spot = new HoverSpot;
        spot->setPos(300, 200);
        spot->setToolTip(QStringLiteral("spot"));
        scene->addItem(spot);
        view = std::make_unique<QGraphicsView>(scene.get());
        view->setObjectName(QStringLiteral("focusView"));
        view->setWindowTitle(QStringLiteral("Focus View"));
        view->resize(450, 350);
        view->show();
        ASSERT_TRUE(QTest::qWaitForWindowExposed(view.get()));
        view->activateWindow();
        ASSERT_TRUE(QTest::qWaitForWindowActive(view.get()));
    }
    /// @brief Destroys the view before the scene, and both before the server.
    void TearDown() override
    {
        view.reset();
        scene.reset();
        GuiTest::TearDown();
    }
    /// @brief The `focus` events so far, as event_read gives them.
    QString focusEvents()
    {
        return text(QStringLiteral("event_read"),
                    { { QStringLiteral("sources"), QJsonArray{ QStringLiteral("focus") } } });
    }
    /// @brief Window coordinates of scene point @p p.
    QPoint inWindow(const QPointF &p) const
    {
        return view->viewport()->mapTo(view.get(), view->mapFromScene(p));
    }
    /// @brief Moves the pointer to @p p, in window coordinates; returns the reply.
    QString moveTo(const QPoint &p)
    {
        return text(QStringLiteral("input_move"),
                    { { QStringLiteral("window"), QStringLiteral("Focus View") },
                      { QStringLiteral("x"), p.x() },
                      { QStringLiteral("y"), p.y() } });
    }
    /// @brief The spot, as the tools name it.
    QString spotName() const
    {
        const auto spotObject = ObjectTree::find(QStringLiteral("QGraphicsItem[toolTip=spot]"));
        return spotObject ? ObjectTree::describeBrief(*spotObject) : QString();
    }

    std::unique_ptr<QGraphicsScene> scene; ///< The scene.
    std::unique_ptr<QGraphicsView> view; ///< Its view, a window of its own.
    QLineEdit *first = nullptr; ///< "firstEditor", in a proxy.
    QLineEdit *second = nullptr; ///< "secondEditor", in a proxy.
    HoverSpot *spot = nullptr; ///< Reacts to hover.
};

} // namespace

TEST_F(FocusHoverTest, FocusIsFollowedThroughTheSceneAndTheProxy)
{
    const QString clicked = text(QStringLiteral("input_click"),
                                 { { QStringLiteral("object"), QStringLiteral("firstEditor") },
                                   { QStringLiteral("settleMs"), 50 } });
    ASSERT_TRUE(first->hasFocus()) << clicked.toStdString();
    // The keyboard tools' reply names the editor, not the view, and how focus got there.
    const QString typed =
            text(QStringLiteral("input_text"), { { QStringLiteral("text"), QStringLiteral("x") } });
    EXPECT_EQ(first->text(), QStringLiteral("x")) << typed.toStdString();
    EXPECT_TRUE(typed.contains(QStringLiteral("Focus: unchanged, ") + ObjectTree::describe(first)))
            << typed.toStdString();
    EXPECT_TRUE(typed.contains(QStringLiteral("the scene's focus item, in ")
                               + ObjectTree::describeBrief(view.get())))
            << typed.toStdString();

    // app_info: focusObject as Qt reports it, and focus, deepest first.
    const QJsonObject info =
            call(QStringLiteral("app_info")).value(QStringLiteral("structuredContent")).toObject();
    const QJsonArray focus = info.value(QStringLiteral("focus")).toArray();
    ASSERT_GE(focus.size(), 3) << QJsonDocument(info).toJson().toStdString();
    EXPECT_EQ(focus.at(0).toObject().value(QStringLiteral("object")).toString(),
              ObjectTree::describe(first));
    EXPECT_EQ(focus.last().toObject().value(QStringLiteral("object")).toString(),
              info.value(QStringLiteral("focusObject")).toString());
}

TEST_F(FocusHoverTest, EachFocusChangeIsAnEventWithItsReason)
{
    text(QStringLiteral("input_click"),
         { { QStringLiteral("object"), QStringLiteral("firstEditor") },
           { QStringLiteral("settleMs"), 50 } });
    text(QStringLiteral("input_click"),
         { { QStringLiteral("object"), QStringLiteral("secondEditor") },
           { QStringLiteral("settleMs"), 50 } });
    ASSERT_TRUE(second->hasFocus());
    QString events = focusEvents();
    EXPECT_TRUE(events.contains(ObjectTree::describe(second)
                                + QStringLiteral(" (MouseFocusReason), from ")
                                + ObjectTree::describeBrief(first)))
            << events.toStdString();

    // Another window takes activation: focus leaves the editor, and that is an event too.
    form->activateWindow();
    ASSERT_TRUE(QTest::qWaitForWindowActive(form.get()));
    QTest::qWait(50);
    events = focusEvents();
    EXPECT_TRUE(events.contains(QStringLiteral("(ActiveWindowFocusReason), from ")
                                + ObjectTree::describeBrief(second)))
            << events.toStdString();
}

TEST_F(FocusHoverTest, ThePointerToolsSayWhatTheyEnteredAndLeft)
{
    const QPoint on = inWindow(spot->scenePos());
    const QPoint off = inWindow(QPointF(200, 250));
    moveTo(off);
    // One jump onto the spot: it gets one hover enter, and the reply says so.
    QString t = moveTo(on);
    EXPECT_EQ(spot->enters, 1);
    EXPECT_TRUE(t.contains(QStringLiteral("Hover: entered ") + spotName())) << t.toStdString();
    t = moveTo(off);
    EXPECT_EQ(spot->leaves, 1);
    EXPECT_TRUE(t.contains(QStringLiteral("Hover: left ") + spotName())) << t.toStdString();
    // A move that changes nothing says nothing about hover.
    t = moveTo(off + QPoint(2, 0));
    EXPECT_FALSE(t.contains(QStringLiteral("Hover:"))) << t.toStdString();
    EXPECT_EQ(spot->enters, 1);
    EXPECT_EQ(spot->leaves, 1);
}

TEST_F(FocusHoverTest, AnItemThatHasGrabbedTheMouseStopsHover)
{
    // Design 0070: while an item holds the mouse, its scene does no hover. The reply says
    // so, rather than that the spot was entered.
    auto *grabber = new HoverSpot;
    grabber->setPos(50, 250);
    grabber->setToolTip(QStringLiteral("grabber"));
    scene->addItem(grabber);
    const QPoint on = inWindow(spot->scenePos());
    moveTo(inWindow(QPointF(200, 250)));
    grabber->grabMouse();
    QString t = moveTo(on);
    EXPECT_EQ(spot->enters, 0);
    EXPECT_FALSE(t.contains(QStringLiteral("Hover: entered"))) << t.toStdString();
    EXPECT_TRUE(t.contains(QStringLiteral("Hover: none delivered: ")
                           + ObjectTree::describeBrief(*ObjectTree::find(
                                   QStringLiteral("QGraphicsItem[toolTip=grabber]")))
                           + QStringLiteral(" has grabbed the mouse in ")))
            << t.toStdString();
    EXPECT_TRUE(t.contains(QStringLiteral("under the pointer and accepting hover: ") + spotName()))
            << t.toStdString();
    // Once the grab ends, the next move delivers the enter, and the reply says so: it
    // compares with what the last reply reported, not with where the pointer was.
    grabber->ungrabMouse();
    t = moveTo(on + QPoint(1, 0));
    EXPECT_EQ(spot->enters, 1);
    EXPECT_TRUE(t.contains(QStringLiteral("Hover: entered ") + spotName())) << t.toStdString();
}

TEST_F(FocusHoverTest, AWidgetThatHasGrabbedTheMouseStopsHover)
{
    moveTo(inWindow(QPointF(200, 250)));
    // The view itself, not its viewport: moves go to it, and the scene sees none.
    view->grabMouse();
    const QString t = moveTo(inWindow(spot->scenePos()));
    view->releaseMouse();
    EXPECT_EQ(spot->enters, 0);
    EXPECT_TRUE(t.contains(QStringLiteral("Hover: none delivered: ")
                           + ObjectTree::describeBrief(view.get())
                           + QStringLiteral(" has grabbed the mouse")))
            << t.toStdString();
}

TEST_F(FocusHoverTest, AnOpenPopupStopsHover)
{
    moveTo(inWindow(QPointF(200, 250)));
    QMenu menu;
    menu.setObjectName(QStringLiteral("openMenu"));
    menu.addAction(QStringLiteral("One"));
    menu.popup(view->mapToGlobal(QPoint(10, 10)));
    ASSERT_TRUE(QTest::qWaitForWindowExposed(&menu));
    const QString t = moveTo(inWindow(spot->scenePos()));
    EXPECT_EQ(spot->enters, 0);
    EXPECT_TRUE(t.contains(QStringLiteral("Hover: none delivered: the popup ")
                           + ObjectTree::describeBrief(&menu)))
            << t.toStdString();
    menu.close();
}

TEST_F(GuiTest, AQuickItemWithAHoverHandlerIsEntered)
{
    QQmlComponent component(&engine);
    component.setData(R"(
        import QtQuick
        Window {
            title: "Hover Window"
            width: 300; height: 200; visible: true
            Rectangle {
                objectName: "hoverBox"
                x: 100; y: 50; width: 80; height: 80
                HoverHandler { }
            }
        }
    )",
                      QUrl());
    const std::unique_ptr<QObject> window(component.create());
    ASSERT_TRUE(window) << component.errorString().toStdString();
    ASSERT_TRUE(QTest::qWaitForWindowExposed(qobject_cast<QWindow *>(window.get())));
    text(QStringLiteral("input_move"),
         { { QStringLiteral("window"), QStringLiteral("Hover Window") },
           { QStringLiteral("x"), 20 },
           { QStringLiteral("y"), 20 } });
    const QString t = text(QStringLiteral("input_move"),
                           { { QStringLiteral("object"), QStringLiteral("hoverBox") } });
    EXPECT_TRUE(t.contains(QStringLiteral("Hover: entered "))
                && t.contains(QStringLiteral("hoverBox")))
            << t.toStdString();
}

TEST_F(GuiTest, AWidgetPopupStopsHoverInAQuickWindowToo)
{
    QQmlComponent component(&engine);
    component.setData(R"(
        import QtQuick
        Window {
            title: "Hover Behind Popup"
            width: 300; height: 200; visible: true
            Rectangle {
                objectName: "boxBehindPopup"
                x: 100; y: 50; width: 80; height: 80
                HoverHandler { objectName: "handlerBehindPopup" }
            }
        }
    )",
                      QUrl());
    const std::unique_ptr<QObject> window(component.create());
    ASSERT_TRUE(window) << component.errorString().toStdString();
    ASSERT_TRUE(QTest::qWaitForWindowExposed(qobject_cast<QWindow *>(window.get())));
    text(QStringLiteral("input_move"),
         { { QStringLiteral("window"), QStringLiteral("Hover Behind Popup") },
           { QStringLiteral("x"), 20 },
           { QStringLiteral("y"), 20 } });
    QMenu menu;
    menu.setObjectName(QStringLiteral("menuOverQuick"));
    menu.addAction(QStringLiteral("One"));
    menu.popup(QPoint(600, 600));
    ASSERT_TRUE(QTest::qWaitForWindowExposed(&menu));
    const QString t = text(QStringLiteral("input_move"),
                           { { QStringLiteral("object"), QStringLiteral("boxBehindPopup") } });
    const QObject *handler = window->findChild<QObject *>(QStringLiteral("handlerBehindPopup"));
    ASSERT_NE(handler, nullptr);
    EXPECT_FALSE(handler->property("hovered").toBool()) << "hover was delivered";
    EXPECT_TRUE(t.contains(QStringLiteral("Hover: none delivered: the popup ")
                           + ObjectTree::describeBrief(&menu)))
            << t.toStdString();
    menu.close();
}
