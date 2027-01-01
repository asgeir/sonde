// Graphics View items as stand-ins, and the stand-in API (design 0052).

#include "guifixture.h"
#include "objectspec_p.h"

#include <sonde/objecttree.h>
#include <sonde/standin.h>
#include <sonde/widgetsintegration.h>

#include <QtCore/QJsonArray>
#include <QtCore/QPointer>
#include <QtGui/QPainter>
#include <QtWidgets/QGraphicsProxyWidget>
#include <QtWidgets/QGraphicsRectItem>
#include <QtWidgets/QGraphicsScene>
#include <QtWidgets/QGraphicsTextItem>
#include <QtWidgets/QGraphicsView>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QScrollBar>

#include <algorithm>
#include <array>
#include <memory>

#ifdef Q_OS_WIN
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#else
#  include <ctime>
#endif

using namespace Sonde;
using namespace SondeTest;

namespace {

/// @brief An item of the test's own, a plain QGraphicsItem, with a registered class name.
class Buoy : public QGraphicsItem
{
public:
    /// @brief Its type(), which the test names "Buoy".
    static constexpr int kType = UserType + 71;
    /// @brief See kType.
    int type() const override { return kType; }
    /// @brief A 20 x 20 square around its position.
    QRectF boundingRect() const override { return { -10, -10, 20, 20 }; }
    /// @brief Draws it.
    void paint(QPainter *painter, const QStyleOptionGraphicsItem * /*option*/,
               QWidget * /*widget*/) override
    {
        painter->drawRect(boundingRect());
    }
};

/// @brief A view that says how many connections its destroyed() has.
class CountingView : public QGraphicsView
{
public:
    using QGraphicsView::QGraphicsView;
    /// @brief The receivers of destroyed().
    int destroyedReceivers() const { return receivers(SIGNAL(destroyed(QObject *))); }
};

/// @brief A scene in a view of its own window: two buoys, a rectangle, a text item and a
///        proxied line edit.
class GraphicsViewTest : public GuiTest
{
protected:
    /// @brief Without the QML window.
    bool withQuick() const override { return false; }

    /// @brief Builds and shows the scene.
    void SetUp() override
    {
        GuiTest::SetUp();
        nameGraphicsItemType(Buoy::kType, QStringLiteral("Buoy"));
        scene = std::make_unique<QGraphicsScene>(0, 0, 400, 300);
        buoy = new Buoy;
        buoy->setToolTip(QStringLiteral("north"));
        buoy->setPos(100, 100);
        buoy->setFlag(QGraphicsItem::ItemIsSelectable);
        scene->addItem(buoy);
        other = new Buoy;
        other->setToolTip(QStringLiteral("south"));
        other->setPos(105, 105); // overlaps the north buoy, below it
        other->setZValue(-1);
        scene->addItem(other);
        rect = scene->addRect(250, 50, 40, 30);
        rect->setToolTip(QStringLiteral("pier"));
        title = scene->addText(QStringLiteral("Harbour"));
        title->setPos(10, 10);
        auto *sceneEdit = new QLineEdit;
        sceneEdit->setObjectName(QStringLiteral("sceneEdit"));
        scene->addWidget(sceneEdit)->setPos(200, 200);
        view = std::make_unique<QGraphicsView>(scene.get());
        view->setObjectName(QStringLiteral("harbourView"));
        view->setWindowTitle(QStringLiteral("Harbour View"));
        view->resize(500, 400);
        view->show();
        ASSERT_TRUE(QTest::qWaitForWindowExposed(view.get()));
    }
    /// @brief Destroys the view before the scene, and both before the server.
    void TearDown() override
    {
        view.reset();
        scene.reset();
        GuiTest::TearDown();
    }
    /// @brief Window coordinates of @p item's centre.
    QPoint centreOf(const QGraphicsItem *item) const
    {
        const QPoint inViewport = view->mapFromScene(item->sceneBoundingRect().center());
        return view->viewport()->mapTo(view.get(), inViewport);
    }

    std::unique_ptr<QGraphicsScene> scene; ///< The scene.
    std::unique_ptr<QGraphicsView> view; ///< Its view, a window of its own.
    Buoy *buoy = nullptr; ///< "north": selectable.
    Buoy *other = nullptr; ///< "south", under the north buoy.
    QGraphicsRectItem *rect = nullptr; ///< "pier".
    QGraphicsTextItem *title = nullptr; ///< "Harbour", a QGraphicsObject.
};

/// @brief The object a spec finds, or nullptr.
QObject *found(const QString &spec)
{
    const auto o = ObjectTree::find(spec);
    return o ? *o : nullptr;
}

} // namespace

TEST_F(GraphicsViewTest, ItemsAreInTheTreeUnderTheirView)
{
    const QString tree = text(QStringLiteral("object_tree"),
                              { { QStringLiteral("root"), QStringLiteral("harbourView") },
                                { QStringLiteral("depth"), 4 } });
    EXPECT_TRUE(tree.contains(QStringLiteral(" Buoy"))) << tree.toStdString();
    EXPECT_TRUE(tree.contains(QStringLiteral(" QGraphicsRectItem"))) << tree.toStdString();
    EXPECT_TRUE(tree.contains(QStringLiteral(" QGraphicsTextItem"))) << tree.toStdString();
    EXPECT_TRUE(tree.contains(QStringLiteral("QLineEdit#sceneEdit"))) << tree.toStdString();

    // Found by class (the registered name, and Qt's from type()), with properties read live.
    QObject *north = found(QStringLiteral("Buoy[toolTip=north]"));
    ASSERT_TRUE(north);
    EXPECT_TRUE(ObjectTree::isStandIn(north));
    EXPECT_TRUE(ObjectTree::isOfClass(north, QStringLiteral("QGraphicsItem")));
    EXPECT_EQ(found(QStringLiteral("QGraphicsRectItem[toolTip=pier]")),
              found(QStringLiteral("QGraphicsItem[toolTip=pier]")));
    const QString inspected =
            text(QStringLiteral("object_inspect"),
                 { { QStringLiteral("object"), QStringLiteral("Buoy[toolTip=north]") } });
    EXPECT_TRUE(inspected.contains(QStringLiteral("inherits: Buoy > QGraphicsItem")))
            << inspected.toStdString();
    EXPECT_TRUE(inspected.contains(QStringLiteral("pos = {\"x\":100,\"y\":100}")))
            << inspected.toStdString();
    // Its own values, in JSON's words (design 0165).
    EXPECT_FALSE(inspected.contains(QStringLiteral("objectName"))) << inspected.toStdString();
    const QString pos = text(QStringLiteral("object_inspect"),
                             { { QStringLiteral("object"), QStringLiteral("Buoy[toolTip=north]") },
                               { QStringLiteral("property"), QStringLiteral("pos") } });
    EXPECT_TRUE(pos.startsWith(QStringLiteral("pos: object"))) << pos.toStdString();
    // The same stand-in each time, and '^' up to its view.
    EXPECT_EQ(found(QStringLiteral("Buoy[toolTip=north]")), north);
    EXPECT_EQ(found(ObjectTree::idFor(north) + QStringLiteral("/^QGraphicsView")), view.get());
}

TEST_F(GraphicsViewTest, ItemsCanBeChangedClickedAndCaptured)
{
    // object_set writes through to the item.
    text(QStringLiteral("object_set"),
         { { QStringLiteral("object"), QStringLiteral("Buoy[toolTip=north]") },
           { QStringLiteral("property"), QStringLiteral("pos") },
           { QStringLiteral("value"),
             QJsonObject{ { QStringLiteral("x"), 150 }, { QStringLiteral("y"), 120 } } } });
    EXPECT_EQ(buoy->pos(), QPointF(150, 120));

    // A click by spec, through a scaled view, reaches the item.
    view->scale(1.5, 1.5);
    const QString clicked =
            text(QStringLiteral("input_click"),
                 { { QStringLiteral("object"), QStringLiteral("Buoy[toolTip=north]") },
                   { QStringLiteral("settleMs"), 0 } });
    EXPECT_TRUE(buoy->isSelected()) << clicked.toStdString();
    EXPECT_FALSE(clicked.contains(QStringLiteral("did not reach"))) << clicked.toStdString();

    // A screenshot by spec is the item, scaled with the view.
    const QString shot =
            text(QStringLiteral("window_screenshot"),
                 { { QStringLiteral("object"), QStringLiteral("Buoy[toolTip=north]") } });
    EXPECT_TRUE(shot.contains(QStringLiteral(", 31x31 px."))
                || shot.contains(QStringLiteral(", 30x30 px.")))
            << shot.toStdString();
}

TEST_F(GraphicsViewTest, ObjectAtNamesTheItemsUnderThePoint)
{
    buoy->setPos(100, 100);
    const QPoint at = centreOf(buoy) + QPoint(4, 4); // where both buoys are
    const QString t = text(QStringLiteral("object_at"),
                           { { QStringLiteral("window"), QStringLiteral("Harbour View") },
                             { QStringLiteral("x"), at.x() },
                             { QStringLiteral("y"), at.y() } });
    EXPECT_TRUE(t.startsWith(ObjectTree::describe(found(QStringLiteral("Buoy[toolTip=north]")))))
            << t.toStdString();
    EXPECT_TRUE(t.contains(QStringLiteral("also under it: ")
                           + ObjectTree::describe(found(QStringLiteral("Buoy[toolTip=south]")))))
            << t.toStdString();
    EXPECT_TRUE(t.contains(QStringLiteral("in ") + ObjectTree::describe(view.get())))
            << t.toStdString();
}

TEST_F(GraphicsViewTest, AGoneItemsIdIsNoLongerFound)
{
    QObject *pier = found(QStringLiteral("QGraphicsRectItem[toolTip=pier]"));
    ASSERT_TRUE(pier);
    const QString id = ObjectTree::idFor(pier);
    delete rect;
    rect = nullptr;
    ObjectTree::children(view.get()); // a walk notices
    QCoreApplication::processEvents(); // the stand-in goes with deleteLater()
    const auto again = ObjectTree::find(id);
    EXPECT_FALSE(again);
}

TEST_F(GraphicsViewTest, AnApplicationsStandInsForPaintedParts)
{
    // The north buoy paints two lamps; the application gives them stand-ins.
    struct Lamp
    {
        QString lampName;
        QRectF rect;
        QString colour;
    };
    const auto lamps = std::make_shared<std::array<Lamp, 2>>(std::array<Lamp, 2>{ {
            { QStringLiteral("top"), QRectF(-10, -10, 20, 10), QStringLiteral("red") },
            { QStringLiteral("bottom"), QRectF(-10, 0, 20, 10), QStringLiteral("green") },
    } });
    ObjectTree::addChildrenProvider(
            QStringLiteral("test.buoy-lamps"), [lamps](QObject *o) -> std::optional<QObjectList> {
                if (!ObjectTree::isOfClass(o, QStringLiteral("Buoy"))
                    || o->property("toolTip").toString() != QLatin1StringView("north"))
                    return std::nullopt;
                QObjectList parts;
                for (std::size_t i = 0; i < lamps->size(); ++i) {
                    StandInFacts facts;
                    facts.className = QStringLiteral("Lamp");
                    facts.objectName = lamps->at(i).lampName;
                    facts.properties = [lamps, i] {
                        return QVariantMap{ { QStringLiteral("colour"), lamps->at(i).colour } };
                    };
                    facts.setProperty = [lamps, i](const QString &property, const QVariant &value) {
                        if (property != QLatin1StringView("colour"))
                            return false;
                        lamps->at(i).colour = value.toString();
                        return true;
                    };
                    facts.rect = [lamps, i] { return lamps->at(i).rect; };
                    parts << ObjectTree::standIn(o, i, facts);
                }
                return parts;
            });
    buoy->setPos(100, 100);

    QObject *bottom = found(QStringLiteral("Buoy[toolTip=north]/Lamp#bottom"));
    ASSERT_TRUE(bottom);
    EXPECT_EQ(bottom->property("colour").toString(), QStringLiteral("green"));
    text(QStringLiteral("object_set"),
         { { QStringLiteral("object"), QStringLiteral("Buoy[toolTip=north]/Lamp#bottom") },
           { QStringLiteral("property"), QStringLiteral("colour") },
           { QStringLiteral("value"), QStringLiteral("white") } });
    EXPECT_EQ(lamps->at(1).colour, QStringLiteral("white"));

    // object_at reaches the painted part under the point.
    const QPoint at = view->viewport()->mapTo(view.get(), view->mapFromScene(QPointF(100, 104)));
    const QString t = text(QStringLiteral("object_at"),
                           { { QStringLiteral("window"), QStringLiteral("Harbour View") },
                             { QStringLiteral("x"), at.x() },
                             { QStringLiteral("y"), at.y() } });
    EXPECT_TRUE(t.startsWith(ObjectTree::describe(bottom))) << t.toStdString();
    ObjectTree::addChildrenProvider(QStringLiteral("test.buoy-lamps"),
                                    [](QObject *) { return std::optional<QObjectList>(); });
}

namespace {

/// @brief The CPU this thread has used: microseconds, or on Windows cycles. Only ratios are
///        compared. Other processes' load doesn't add to it, as it adds to the time on the
///        clock. Not GetThreadTimes() on Windows: it moves in scheduler ticks of about
///        15.6 ms, so a short walk can read as nothing.
qint64 threadCpuUsed()
{
#ifdef Q_OS_WIN
    ULONG64 cycles = 0;
    QueryThreadCycleTime(GetCurrentThread(), &cycles);
    return static_cast<qint64>(cycles);
#else
    timespec now{ };
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &now);
    return static_cast<qint64>(now.tv_sec) * 1000000 + now.tv_nsec / 1000;
#endif
}

} // namespace

TEST_F(GraphicsViewTest, ALargeSceneGrowsInStepWithItsItems)
{
    // object_tree over a scene of 16,000 items takes about eight times as long as over 2,000:
    // each item costs the same, however many there are (design 0052). Checking each item
    // against a list of all of them would make it 64 times; even a part of the walk doing
    // that made it about 21. Timed against the same machine, not a fixed limit, which a slow
    // runner would miss; eight times as many items, so linear and worse are far apart.
    //
    // Timed in this thread's CPU time, where the walk runs (the server's thread), not on the
    // clock: ctest's other tests come in bursts, which a 100 ms walk can miss and a 1.7 s one
    // can't, so on the clock a busy runner made it 18 (Qt 6.12 on macOS CI, 2026-12-07).
    //
    // CPU time grows under load too, less: a core's other hyperthread and the cache it shares
    // slow what runs on it. So each sample is as long as the other, eight walks of the small
    // scene against one of the large, taken in turns: a burst of load that lands on one lands
    // on the other as often. When the large scene's walks came after all the small ones', a
    // 7.5 ms walk found a quiet moment that a 121 ms one didn't, and made it 16.1 (GCC's job on
    // Linux CI, 2027-01-01). With 12 busy loops on 4 CPUs, that way went from 8.4 to as much as
    // 11.8.
    const auto addBuoys = [](QGraphicsScene &to, int count) {
        for (int i = 0; i < count; ++i) {
            auto *b = new Buoy;
            const int row = i / 100; // whole rows of 100
            b->setPos(i % 100 * 4.0, row * 6.0);
            to.addItem(b);
        }
    };
    addBuoys(*scene, 2000);
    QGraphicsScene largeScene;
    addBuoys(largeScene, 16000);
    largeScene.addRect(250, 50, 40, 30); // what the walk looks for, as in the small scene
    // Its window is made, so it is in the tree, but not shown: a shown view paints its 16,000
    // items whenever the client waits for a reply, in whichever sample is being timed.
    QGraphicsView largeView(&largeScene);
    (void)largeView.winId();
    // Each view is named by its id, whose search stops at the first match, in the order of
    // the windows. By a name, the search went through both scenes, which made a walk of the
    // small one as long as one of the large. The small scene's view came first, so it is found
    // at once; the large one's search goes through the small scene on the way, which adds an
    // eighth or so to the large walk: towards failing, never towards passing. (One view
    // showing each scene in turn kept the rest the same, but made the stand-ins again at
    // every change, and that made the test too slow for Windows' Debug build.)
    const QObjectList windows = ObjectTree::roots();
    ASSERT_LT(windows.indexOf(view.get()), windows.indexOf(&largeView))
            << "the search for the large scene's view no longer finds the small one's first";
    const auto walk = [this](const QString &root) {
        // The walk is what is timed, so wait for its reply however long it takes: the client's
        // usual 5 seconds would end a slow runner's walk early, and time the wait instead of
        // the walk. ctest's limit on the whole test still catches a walk that never ends.
        constexpr int noLimitMs = 10 * 60 * 1000;
        const QJsonObject r = client->callTool(
                QStringLiteral("object_tree"),
                { { QStringLiteral("root"), root },
                  { QStringLiteral("className"), QStringLiteral("QGraphicsRectItem") } },
                noLimitMs);
        EXPECT_TRUE(resultText(r).contains(QStringLiteral("QGraphicsRectItem")))
                << resultText(r).toStdString();
    };
    const QString fewRoot = ObjectTree::idFor(view.get());
    const QString manyRoot = ObjectTree::idFor(&largeView);
    walk(fewRoot); // the first walk makes the stand-ins
    walk(manyRoot);
    const auto cpuOfWalks = [&walk](const QString &root, int walks) {
        const qint64 start = threadCpuUsed();
        for (int i = 0; i < walks; ++i)
            walk(root);
        return std::max<qint64>(threadCpuUsed() - start, 1);
    };
    // Each round's two samples are taken one after the other, under the same load, so each
    // round's ratio is compared, and the middle of four: a burst of load on either side moves
    // one round's ratio, not the middle. With no load this way reads about 9.4; with 12 busy
    // loops on 4 CPUs, 8.0 to 10.8, where the fastest of each side, from different rounds,
    // went to 11.8.
    std::array<double, 4> ratios{ }; // a walk of 16,000 items against one of 2,000
    QString samples;
    for (double &ratio : ratios) {
        const qint64 fewItems = cpuOfWalks(fewRoot, 8);
        const qint64 manyItems = cpuOfWalks(manyRoot, 1);
        ratio = 8.0 * static_cast<double>(manyItems) / static_cast<double>(fewItems);
        samples += QStringLiteral(" %1/%2").arg(manyItems).arg(fewItems);
    }
    std::sort(ratios.begin(), ratios.end());
    const double middle = (ratios.at(1) + ratios.at(2)) / 2;
    // In step: about 8. Twice that is the limit.
    EXPECT_LT(middle, 16.0) << "1 walk of 16,000 items / 8 walks of 2,000, in each round:"
                            << samples.toStdString()
                            << " (CPU: microseconds, or cycles on Windows)";
}

// Design 0092: the view's destroyed() is connected once, however often its items' stand-ins
// go and come back.
TEST_F(GraphicsViewTest, AnOwnersStandInsComingBackDoNotConnectAgain)
{
    QGraphicsScene own(0, 0, 100, 100);
    CountingView counting(&own);
    auto *item = own.addRect(10, 10, 20, 20);
    (void)ObjectTree::children(&counting); // makes the item's stand-in
    const int once = counting.destroyedReceivers();
    for (int i = 0; i < 5; ++i) {
        own.removeItem(item);
        (void)ObjectTree::children(&counting); // forgets it: the view has none now
        own.addItem(item);
        (void)ObjectTree::children(&counting); // and makes it again
    }
    EXPECT_EQ(counting.destroyedReceivers(), once);
}

// Design 0092: a spec made for an item names the item's class, not the C++ class StandIn, so
// it finds the item (a recording aims at it, not at the view).
TEST_F(GraphicsViewTest, ASpecForAnItemNamesItsClass)
{
    QObject *pier = found(QStringLiteral("QGraphicsRectItem[toolTip=pier]"));
    ASSERT_TRUE(pier);
    const QString spec = ObjectTree::uniqueSpecFor(pier);
    EXPECT_TRUE(spec.contains(QStringLiteral("QGraphicsRectItem"))) << spec.toStdString();
    EXPECT_EQ(found(spec), pier) << spec.toStdString();
}

// Design 0092: a hidden item is left out of object_tree, as a hidden widget is.
TEST_F(GraphicsViewTest, AHiddenItemIsLeftOutOfTheTree)
{
    const QJsonObject args{ { QStringLiteral("root"), QStringLiteral("harbourView") },
                            { QStringLiteral("depth"), 4 } };
    ASSERT_TRUE(text(QStringLiteral("object_tree"), args)
                        .contains(QStringLiteral("QGraphicsRectItem")));
    rect->setVisible(false);
    const QString tree = text(QStringLiteral("object_tree"), args);
    // Named in the note on what was left out, not as a line of the tree.
    for (const QString &line : tree.split(QLatin1Char('\n'))) {
        if (line.trimmed().startsWith(QLatin1Char('@'))) {
            EXPECT_FALSE(line.contains(QStringLiteral("QGraphicsRectItem"))) << tree.toStdString();
        }
    }
    EXPECT_TRUE(tree.contains(QStringLiteral("omitted"))) << tree.toStdString();
}

// Design 0092: an item that ignores transformations is drawn at its position, unscaled. In a
// zoomed view its scene rectangle is somewhere else, so a click aims where it is drawn.
TEST_F(GraphicsViewTest, AnItemThatIgnoresTransformationsIsClickedWhereItIsDrawn)
{
    auto *pin = scene->addRect(0, 0, 20, 20); // its corner at its position, not its centre
    pin->setToolTip(QStringLiteral("pin"));
    pin->setPos(60, 60);
    pin->setFlag(QGraphicsItem::ItemIgnoresTransformations);
    pin->setFlag(QGraphicsItem::ItemIsSelectable);
    view->scale(3, 3);
    view->centerOn(pin->pos());
    const QString clicked =
            text(QStringLiteral("input_click"),
                 { { QStringLiteral("object"), QStringLiteral("QGraphicsRectItem[toolTip=pin]") },
                   { QStringLiteral("settleMs"), 0 } });
    EXPECT_TRUE(pin->isSelected()) << clicked.toStdString();
    EXPECT_FALSE(clicked.contains(QStringLiteral("did not reach"))) << clicked.toStdString();
}

// Design 0092: a scene shown in two views is clicked through the one that shows the item.
TEST_F(GraphicsViewTest, AnItemIsClickedThroughAViewThatShowsIt)
{
    // The first view shows only the top-left corner of the scene, away from the buoy.
    view->scale(8, 8);
    view->centerOn(0, 0);
    QGraphicsView second(scene.get());
    second.setWindowTitle(QStringLiteral("Second View"));
    second.resize(500, 400);
    second.show();
    ASSERT_TRUE(QTest::qWaitForWindowExposed(&second));
    const QString clicked =
            text(QStringLiteral("input_click"),
                 { { QStringLiteral("object"), QStringLiteral("Buoy[toolTip=north]") },
                   { QStringLiteral("settleMs"), 0 } });
    EXPECT_TRUE(buoy->isSelected()) << clicked.toStdString();
    EXPECT_TRUE(clicked.contains(QStringLiteral("Second View"))) << clicked.toStdString();
}

// Design 0092: an item no view shows fails, rather than clicking outside the viewport.
TEST_F(GraphicsViewTest, AnItemOutsideTheViewportFails)
{
    view->scale(8, 8);
    view->centerOn(0, 0);
    const QJsonObject result =
            call(QStringLiteral("input_click"),
                 { { QStringLiteral("object"), QStringLiteral("Buoy[toolTip=north]") } });
    const QString t = result.value(QStringLiteral("content"))
                              .toArray()
                              .at(0)
                              .toObject()
                              .value(QStringLiteral("text"))
                              .toString();
    EXPECT_TRUE(result.value(QStringLiteral("isError")).toBool()) << t.toStdString();
    EXPECT_TRUE(t.contains(QStringLiteral("outside the visible part of the view; scroll it "
                                          "into view first")))
            << t.toStdString();
    EXPECT_FALSE(buoy->isSelected());
}

// Design 0092: a click on an item that another item covers says it missed.
TEST_F(GraphicsViewTest, AClickOnACoveredItemSaysItMissed)
{
    other->setPos(buoy->pos()); // the south buoy, under the north one, exactly
    const QString clicked =
            text(QStringLiteral("input_click"),
                 { { QStringLiteral("object"), QStringLiteral("Buoy[toolTip=south]") },
                   { QStringLiteral("settleMs"), 0 } });
    EXPECT_TRUE(clicked.contains(QStringLiteral("did not reach"))) << clicked.toStdString();
}

// Design 0092: aimed at the view itself, or its viewport, input over an item reaches what it
// was aimed at; the item on top is inside the view, not something covering it. (Dolphin's
// scroll over its item view said "did not reach".)
TEST_F(GraphicsViewTest, InputAimedAtTheViewOverAnItemReachesIt)
{
    view->scale(4, 4); // the scene is larger than the viewport, so the view scrolls
    view->centerOn(buoy);
    const QPoint atBuoy = centreOf(buoy);
    const int before = view->verticalScrollBar()->value();
    for (const QWidget *aimedAt : { static_cast<const QWidget *>(view.get()),
                                    static_cast<const QWidget *>(view->viewport()) }) {
        const QPoint at = aimedAt->mapFrom(view.get(), atBuoy);
        const QJsonObject args{ { QStringLiteral("object"), ObjectTree::idFor(aimedAt) },
                                { QStringLiteral("x"), at.x() },
                                { QStringLiteral("y"), at.y() },
                                { QStringLiteral("settleMs"), 0 } };
        QJsonObject wheelArgs = args;
        wheelArgs.insert(QStringLiteral("deltaY"), 1);
        const QString wheel = text(QStringLiteral("input_scroll"), wheelArgs);
        EXPECT_FALSE(wheel.contains(QStringLiteral("did not reach"))) << wheel.toStdString();
        const QString clicked = text(QStringLiteral("input_click"), args);
        EXPECT_FALSE(clicked.contains(QStringLiteral("did not reach"))) << clicked.toStdString();
    }
    EXPECT_GT(view->verticalScrollBar()->value(), before);
}
