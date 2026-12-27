// model_read for views without a model: rows providers and accessibility (design 0101).

#include "guifixture.h"

#include <sonde/itemviews.h>
#include <sonde/objecttree.h>

#include <QtCore/QHash>
#include <QtCore/QPointer>
#include <QtCore/QStringListModel>
#include <QtGui/QAccessible>
#include <QtGui/QPainter>
#include <QtWidgets/QAccessibleWidget>
#include <QtWidgets/QListView>
#include <QtWidgets/QVBoxLayout>

using namespace Sonde;
using namespace SondeTest;

namespace {

/// @brief A view that paints its items itself, from a list of its own, as Dolphin's does.
class PaintedView : public QWidget
{
    Q_OBJECT
public:
    /// @brief Makes the view under @p parent.
    explicit PaintedView(QWidget *parent) : QWidget(parent) { }
    /// @brief Removes the items' accessible interfaces.
    ~PaintedView() override
    {
        for (const QAccessible::Id id : std::as_const(ids))
            QAccessible::deleteAccessibleInterface(id);
    }
    Q_DISABLE_COPY_MOVE(PaintedView)

    /// @brief Item @p i's rectangle in the view.
    QRect itemRect(int i) const { return { 0, i * kItemHeight, width(), kItemHeight }; }

    QStringList items; ///< The items, in the order shown.
    int selected = -1; ///< The selected item, or -1.
    QHash<int, QAccessible::Id> ids; ///< Each item's registered accessible interface.
    static constexpr int kItemHeight = 20; ///< Height of an item.

protected:
    /// @brief Paints the items' text.
    void paintEvent(QPaintEvent * /*event*/) override
    {
        QPainter p(this);
        for (int i = 0; i < items.size(); ++i)
            p.drawText(itemRect(i), items.at(i));
    }
};

/// @brief One item of a PaintedView, for screen readers.
class PaintedItem : public QAccessibleInterface
{
public:
    /// @brief Item @p index of @p view.
    PaintedItem(PaintedView *view, int index) : m_view(view), m_index(index) { }
    /// @brief Whether the view still exists.
    bool isValid() const override { return m_view; }
    /// @brief None: an item is no QObject.
    QObject *object() const override { return nullptr; }
    /// @brief None: the view's window is used.
    QWindow *window() const override { return nullptr; }
    /// @brief None: an item has no children.
    QAccessibleInterface *childAt(int /*x*/, int /*y*/) const override { return nullptr; }
    /// @brief The view's interface.
    QAccessibleInterface *parent() const override
    {
        return QAccessible::queryAccessibleInterface(m_view);
    }
    /// @brief None: an item has no children.
    QAccessibleInterface *child(int /*index*/) const override { return nullptr; }
    /// @brief None.
    int childCount() const override { return 0; }
    /// @brief None: an item has no children.
    int indexOfChild(const QAccessibleInterface * /*child*/) const override { return -1; }
    /// @brief The item's name, and a description.
    QString text(QAccessible::Text t) const override
    {
        if (!m_view)
            return { };
        if (t == QAccessible::Name)
            return m_view->items.value(m_index);
        if (t == QAccessible::Description)
            return QStringLiteral("Plain text document");
        return { };
    }
    /// @brief Ignored: the items are read only.
    void setText(QAccessible::Text /*t*/, const QString & /*text*/) override { }
    /// @brief The item's rectangle on the screen.
    QRect rect() const override
    {
        if (!m_view)
            return { };
        const QRect r = m_view->itemRect(m_index);
        return { m_view->mapToGlobal(r.topLeft()), r.size() };
    }
    /// @brief A list item.
    QAccessible::Role role() const override { return QAccessible::ListItem; }
    /// @brief Selectable, and selected if it is.
    QAccessible::State state() const override
    {
        QAccessible::State s;
        s.selectable = true;
        s.selected = m_view && m_view->selected == m_index;
        return s;
    }

private:
    QPointer<PaintedView> m_view; ///< The view.
    int m_index; ///< Which item.
};

/// @brief A PaintedView for screen readers: a list of its items.
class PaintedViewAccessible : public QAccessibleWidget
{
public:
    /// @brief The interface of @p view.
    explicit PaintedViewAccessible(PaintedView *view) : QAccessibleWidget(view, QAccessible::List)
    {
    }
    /// @brief One child per item.
    int childCount() const override { return static_cast<int>(view()->items.size()); }
    /// @brief Item @p index's interface, made the first time it is asked for.
    QAccessibleInterface *child(int index) const override
    {
        PaintedView *v = view();
        if (index < 0 || index >= v->items.size())
            return nullptr;
        if (!v->ids.contains(index)) {
            // QAccessible owns the interface, and ~PaintedView() deletes it.
            // NOLINTBEGIN(clang-analyzer-cplusplus.NewDeleteLeaks)
            auto *item = new PaintedItem(v, index);
            v->ids.insert(index, QAccessible::registerAccessibleInterface(item));
            // NOLINTEND(clang-analyzer-cplusplus.NewDeleteLeaks)
        }
        return QAccessible::accessibleInterface(v->ids.value(index));
    }

private:
    /// @brief The view.
    PaintedView *view() const { return static_cast<PaintedView *>(widget()); }
};

/// @brief Makes the interface of a PaintedView.
QAccessibleInterface *paintedViewFactory(const QString &className, QObject *object)
{
    if (className == QLatin1StringView("PaintedView"))
        return new PaintedViewAccessible(static_cast<PaintedView *>(object));
    return nullptr;
}

/// @brief GuiTest plus a window with a PaintedView of four files.
class ItemViewTest : public GuiTest
{
protected:
    /// @brief Builds the window.
    void SetUp() override
    {
        GuiTest::SetUp();
        QAccessible::installFactory(paintedViewFactory);
        page = std::make_unique<QWidget>();
        page->setWindowTitle(QStringLiteral("Item View Window"));
        page->resize(300, 200);
        view = new PaintedView(page.get());
        view->setObjectName(QStringLiteral("files"));
        view->items = { QStringLiteral("zeta.txt"), QStringLiteral("alpha.txt"),
                        QStringLiteral("mid.txt"), QStringLiteral("beta.txt") };
        view->selected = 2;
        view->setGeometry(10, 20, 200, 100);
        page->show();
        ASSERT_TRUE(QTest::qWaitForWindowExposed(page.get()));
    }

    /// @brief Removes the factory and the window.
    void TearDown() override
    {
        page.reset();
        QAccessible::removeFactory(paintedViewFactory);
        GuiTest::TearDown();
    }

    /// @brief model_read's structured content for @p args.
    QJsonObject read(const QJsonObject &args)
    {
        return call(QStringLiteral("model_read"), args)
                .value(QStringLiteral("structuredContent"))
                .toObject();
    }

    std::unique_ptr<QWidget> page; ///< The window.
    PaintedView *view = nullptr; ///< The view, "files".
};

/// @brief Row @p row's first cell's text in model_read's structured @p s.
QString cellText(const QJsonObject &s, int row, int column = 0)
{
    return s.value(QStringLiteral("rows"))
            .toArray()
            .at(row)
            .toObject()
            .value(QStringLiteral("cells"))
            .toArray()
            .at(column)
            .toObject()
            .value(QStringLiteral("display"))
            .toString();
}

} // namespace

TEST_F(ItemViewTest, AViewWithoutAModelIsReadThroughAccessibility)
{
    const QJsonObject r = call(QStringLiteral("model_read"),
                               { { QStringLiteral("object"), QStringLiteral("files") } });
    ASSERT_FALSE(r.value(QStringLiteral("isError")).toBool())
            << QJsonDocument(r).toJson().toStdString();
    const QJsonObject s = r.value(QStringLiteral("structuredContent")).toObject();
    EXPECT_EQ(s.value(QStringLiteral("source")).toString(), QStringLiteral("accessibility"));
    EXPECT_EQ(s.value(QStringLiteral("rowCount")).toInt(), 4);
    // In the order shown, with where each is in window coordinates, and what is selected.
    EXPECT_EQ(cellText(s, 0), QStringLiteral("zeta.txt"));
    EXPECT_EQ(cellText(s, 3), QStringLiteral("beta.txt"));
    const QJsonObject mid = s.value(QStringLiteral("rows")).toArray().at(2).toObject();
    const QPointF centre = QRectF(view->itemRect(2)).center() + view->mapTo(page.get(), QPoint());
    EXPECT_EQ(mid.value(QStringLiteral("centre")).toObject().value(QStringLiteral("x")).toInt(),
              qRound(centre.x()));
    EXPECT_EQ(mid.value(QStringLiteral("centre")).toObject().value(QStringLiteral("y")).toInt(),
              qRound(centre.y()));
    EXPECT_TRUE(mid.value(QStringLiteral("selected")).toBool());
    EXPECT_EQ(mid.value(QStringLiteral("description")).toString(),
              QStringLiteral("Plain text document"));
    const QString t = resultText(r);
    EXPECT_TRUE(t.contains(QStringLiteral("no item model; read through accessibility")))
            << t.toStdString();

    // 'find' and 'row' work as for a model.
    const QJsonObject found = read({ { QStringLiteral("object"), QStringLiteral("files") },
                                     { QStringLiteral("find"), QStringLiteral("ALPHA") } });
    ASSERT_EQ(found.value(QStringLiteral("rows")).toArray().size(), 1);
    EXPECT_EQ(found.value(QStringLiteral("rows"))
                      .toArray()
                      .at(0)
                      .toObject()
                      .value(QStringLiteral("row"))
                      .toInt(),
              1);
    const QJsonObject paged = read({ { QStringLiteral("object"), QStringLiteral("files") },
                                     { QStringLiteral("row"), 2 },
                                     { QStringLiteral("rows"), 1 } });
    EXPECT_EQ(cellText(paged, 0), QStringLiteral("mid.txt"));
    EXPECT_TRUE(paged.value(QStringLiteral("more")).toBool());

    // Compact, the row keeps where to click and what is selected (design 0161).
    const QJsonObject compact = read({ { QStringLiteral("object"), QStringLiteral("files") },
                                       { QStringLiteral("compact"), true } });
    const QJsonObject third = compact.value(QStringLiteral("rows")).toArray().at(2).toObject();
    EXPECT_EQ(third.value(QStringLiteral("cells")).toArray(),
              QJsonArray{ QStringLiteral("mid.txt") });
    EXPECT_TRUE(third.value(QStringLiteral("selected")).toBool());
    EXPECT_TRUE(third.contains(QStringLiteral("centre")));
}

TEST_F(ItemViewTest, AListInsideTheObjectIsNamed)
{
    // The window holds the list: its rows are read, and the answer says whose they are.
    page->setObjectName(QStringLiteral("page"));
    const QJsonObject r = call(QStringLiteral("model_read"),
                               { { QStringLiteral("object"), QStringLiteral("page") } });
    ASSERT_FALSE(r.value(QStringLiteral("isError")).toBool())
            << QJsonDocument(r).toJson().toStdString();
    EXPECT_EQ(r.value(QStringLiteral("structuredContent"))
                      .toObject()
                      .value(QStringLiteral("rowCount")),
              4);
    const QString t = resultText(r);
    EXPECT_TRUE(t.contains(QStringLiteral("They are the rows of %1, inside it.")
                                   .arg(ObjectTree::describeBrief(view))))
            << t.toStdString();

    // The view itself is read as itself.
    const QString own = resultText(call(QStringLiteral("model_read"),
                                        { { QStringLiteral("object"), QStringLiteral("files") } }));
    EXPECT_FALSE(own.contains(QStringLiteral("inside it"))) << own.toStdString();
}

TEST_F(ItemViewTest, ARowsProviderComesBeforeAccessibilityAndAModel)
{
    // The application's rows, with columns accessibility doesn't give.
    QStringListModel model({ QStringLiteral("from the model") });
    auto *modelled = new QListView(page.get());
    modelled->setObjectName(QStringLiteral("modelled"));
    modelled->setModel(&model);
    ItemViews::addRowsProvider(
            QStringLiteral("test"),
            [v = QPointer<PaintedView>(view), modelled = QPointer<QListView>(modelled)](
                    QObject *o, int first, int count) -> std::optional<ItemViews::Rows> {
                if (o == modelled) {
                    return ItemViews::Rows{
                        1,
                        { },
                        { { { QStringLiteral("from the provider") }, { }, false, false, { } } }
                    };
                }
                if (o != v)
                    return std::nullopt;
                ItemViews::Rows rows;
                rows.total = static_cast<int>(v->items.size());
                rows.headers = { QStringLiteral("Name"), QStringLiteral("Size") };
                for (int i = first; i < rows.total && rows.rows.size() < count; ++i) {
                    rows.rows << ItemViews::Row{ { v->items.at(i), QString::number(i * 10) },
                                                 v->itemRect(i),
                                                 i == v->selected,
                                                 false,
                                                 { { QStringLiteral("path"),
                                                     QStringLiteral("/tmp/") + v->items.at(i) } } };
                }
                return rows;
            });

    const QJsonObject s =
            read({ { QStringLiteral("object"), QStringLiteral("files") },
                   { QStringLiteral("columns"), QJsonArray{ QStringLiteral("size") } } });
    EXPECT_EQ(s.value(QStringLiteral("source")).toString(), QStringLiteral("provider"));
    EXPECT_EQ(s.value(QStringLiteral("headers")).toArray(), QJsonArray{ QStringLiteral("Size") });
    EXPECT_EQ(cellText(s, 1), QStringLiteral("10"));
    const QJsonObject row = s.value(QStringLiteral("rows")).toArray().at(1).toObject();
    EXPECT_EQ(row.value(QStringLiteral("path")).toString(), QStringLiteral("/tmp/alpha.txt"));
    const QPointF centre = QRectF(view->itemRect(1)).center() + view->mapTo(page.get(), QPoint());
    EXPECT_EQ(row.value(QStringLiteral("centre")).toObject().value(QStringLiteral("y")).toInt(),
              qRound(centre.y()));

    const QJsonObject over = read({ { QStringLiteral("object"), QStringLiteral("modelled") } });
    EXPECT_EQ(over.value(QStringLiteral("source")).toString(), QStringLiteral("provider"));
    EXPECT_EQ(cellText(over, 0), QStringLiteral("from the provider"));

    // Removed, the model is read again (design 0102).
    ItemViews::removeRowsProvider(QStringLiteral("test"));
    const QJsonObject again = read({ { QStringLiteral("object"), QStringLiteral("modelled") } });
    EXPECT_FALSE(again.contains(QStringLiteral("source")));
    EXPECT_EQ(again.value(QStringLiteral("rows"))
                      .toArray()
                      .at(0)
                      .toObject()
                      .value(QStringLiteral("cells"))
                      .toArray()
                      .at(0)
                      .toObject()
                      .value(QStringLiteral("display"))
                      .toString(),
              QStringLiteral("from the model"));
}

TEST_F(ItemViewTest, AQtQuickListIsReadThroughAccessibility)
{
    QQmlComponent component(&engine);
    component.setData(R"(
        import QtQuick
        Window {
            title: "Accessible List"
            width: 200; height: 120; visible: true
            ListView {
                objectName: "names"
                anchors.fill: parent
                model: ["first", "second"]
                // Each item inside a plain Item: on Qt 6.8 only the Text is accessible, and
                // on later versions the wrapper is too, with the Text below it.
                delegate: Item {
                    required property string modelData
                    width: 200; height: 20
                    Text {
                        text: parent.modelData
                        Accessible.role: Accessible.ListItem; Accessible.name: parent.modelData
                    }
                }
            }
        }
    )",
                      QUrl());
    const std::unique_ptr<QObject> window(component.create());
    ASSERT_TRUE(window) << component.errorString().toStdString();
    ASSERT_TRUE(QTest::qWaitForWindowExposed(qobject_cast<QWindow *>(window.get())));
    const QJsonObject r = call(QStringLiteral("model_read"),
                               { { QStringLiteral("object"), QStringLiteral("names") } });
    const QJsonObject s = r.value(QStringLiteral("structuredContent")).toObject();
    ASSERT_FALSE(s.isEmpty()) << resultText(r).toStdString();
    EXPECT_EQ(s.value(QStringLiteral("source")).toString(), QStringLiteral("accessibility"));
    EXPECT_EQ(s.value(QStringLiteral("rowCount")).toInt(), 2);
    EXPECT_EQ(cellText(s, 0), QStringLiteral("first"));
    EXPECT_EQ(cellText(s, 1), QStringLiteral("second"));
}

TEST_F(ItemViewTest, AWidgetWithNoRowsSaysHowToGiveThem)
{
    auto *plain = new QWidget(page.get());
    plain->setObjectName(QStringLiteral("plain"));
    const QJsonObject r = call(QStringLiteral("model_read"),
                               { { QStringLiteral("object"), QStringLiteral("plain") } });
    EXPECT_TRUE(r.value(QStringLiteral("isError")).toBool());
    EXPECT_TRUE(resultText(r).contains(QStringLiteral("Sonde::ItemViews::addRowsProvider()")))
            << resultText(r).toStdString();
}

#include "test_itemviews.moc"
