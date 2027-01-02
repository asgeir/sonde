// model_read / model_locate.

#include "guifixture.h"

#include <sonde/objecttree.h>

#include <QtCore/QItemSelection>
#include <QtCore/QSortFilterProxyModel>
#include <QtCore/QStringListModel>
#include <QtCore/QJsonDocument>
#include <QtGui/QStandardItemModel>
#include <QtWidgets/QComboBox>
#include <QtWidgets/QHeaderView>
#include <QtWidgets/QTableView>
#include <QtWidgets/QTreeView>

using namespace Sonde;
using namespace SondeTest;

namespace {

/// @brief GuiTest plus a table, a tree and a combo box in their own window.
class ModelTest : public GuiTest
{
protected:
    /// @brief Builds the models and views.
    void SetUp() override
    {
        GuiTest::SetUp();
        page = std::make_unique<QWidget>();
        page->setObjectName(QStringLiteral("modelPage"));
        page->setWindowTitle(QStringLiteral("Model Window"));
        auto *layout = new QVBoxLayout(page.get());

        table = new QStandardItemModel(100, 3, page.get());
        table->setObjectName(QStringLiteral("tableModel"));
        table->setHorizontalHeaderLabels(
                { QStringLiteral("Name"), QStringLiteral("Qty"), QStringLiteral("Note") });
        for (int r = 0; r < 100; ++r) {
            auto *nameItem = new QStandardItem(QStringLiteral("row %1").arg(r));
            nameItem->setCheckable(true);
            nameItem->setCheckState(r % 2 ? Qt::Checked : Qt::Unchecked);
            nameItem->setToolTip(QStringLiteral("tip %1").arg(r));
            table->setItem(r, 0, nameItem);
            table->setItem(r, 1, new QStandardItem(QString::number(r * 10)));
            table->setItem(r, 2,
                           new QStandardItem(r == 42 ? QStringLiteral("the answer") : QString()));
        }
        tableView = new QTableView;
        tableView->setObjectName(QStringLiteral("tableView"));
        tableView->setModel(table);

        tree = new QStandardItemModel(page.get());
        for (int r = 0; r < 3; ++r) {
            auto *top = new QStandardItem(QStringLiteral("folder %1").arg(r));
            for (int c = 0; c < r; ++c)
                top->appendRow(new QStandardItem(QStringLiteral("file %1.%2").arg(r).arg(c)));
            tree->appendRow(top);
        }
        treeView = new QTreeView;
        treeView->setObjectName(QStringLiteral("treeView"));
        treeView->setModel(tree);

        combo = new QComboBox;
        combo->setObjectName(QStringLiteral("combo"));
        combo->addItems(
                { QStringLiteral("small"), QStringLiteral("medium"), QStringLiteral("large") });

        for (QWidget *w : std::initializer_list<QWidget *>{ tableView, treeView, combo })
            layout->addWidget(w);
        page->resize(400, 400);
        page->move(500, 300);
        page->show();
        ASSERT_TRUE(QTest::qWaitForWindowExposed(page.get()));
    }

    /// @brief Destroys the window before the fixture's.
    void TearDown() override
    {
        page.reset();
        GuiTest::TearDown();
    }

    /// @brief The structured content of a tool's result.
    QJsonObject structured(const QString &tool, const QJsonObject &args)
    {
        return call(tool, args).value(QStringLiteral("structuredContent")).toObject();
    }

    std::unique_ptr<QWidget> page; ///< The window holding the views.
    QStandardItemModel *table = nullptr; ///< 100 x 3, checkable first column, tool tips.
    QTableView *tableView = nullptr; ///< Shows table.
    QStandardItemModel *tree = nullptr; ///< folder 0..2, folder r has r children.
    QTreeView *treeView = nullptr; ///< Shows tree.
    QComboBox *combo = nullptr; ///< small, medium, large.
};

} // namespace

TEST_F(ModelTest, ReadsATableThroughItsView)
{
    const QString t = text(QStringLiteral("model_read"),
                           { { QStringLiteral("object"), QStringLiteral("tableView") },
                             { QStringLiteral("rows"), 3 } });
    EXPECT_TRUE(t.contains(QStringLiteral("100 row(s) x 3 column(s), shown by")))
            << t.toStdString();
    EXPECT_TRUE(t.contains(QStringLiteral("columns: Name | Qty | Note"))) << t.toStdString();
    EXPECT_TRUE(t.contains(QStringLiteral("2: row 2 | 20 | "))) << t.toStdString();
    EXPECT_TRUE(t.contains(QStringLiteral("More rows"))) << t.toStdString();

    const QJsonObject page2 =
            structured(QStringLiteral("model_read"),
                       { { QStringLiteral("object"), QStringLiteral("tableView") },
                         { QStringLiteral("row"), 95 },
                         { QStringLiteral("rows"), 10 } });
    EXPECT_EQ(page2.value(QStringLiteral("rows")).toArray().size(), 5);
    EXPECT_FALSE(page2.value(QStringLiteral("more")).toBool());
    EXPECT_EQ(page2.value(QStringLiteral("rowCount")).toInt(), 100);
}

TEST_F(ModelTest, NoRowsGivesTheCount)
{
    // Tour run 17's agent asked for none to count them, and got one.
    const QJsonObject none = structured(QStringLiteral("model_read"),
                                        { { QStringLiteral("object"), QStringLiteral("tableView") },
                                          { QStringLiteral("rows"), 0 } });
    EXPECT_TRUE(none.value(QStringLiteral("rows")).toArray().isEmpty());
    EXPECT_EQ(none.value(QStringLiteral("rowCount")).toInt(), 100);
    EXPECT_TRUE(none.value(QStringLiteral("more")).toBool());
    EXPECT_EQ(none.value(QStringLiteral("headers")).toArray().size(), 3);
}

TEST_F(ModelTest, FindAndRoles)
{
    const QString found = text(QStringLiteral("model_read"),
                               { { QStringLiteral("object"), QStringLiteral("tableView") },
                                 { QStringLiteral("find"), QStringLiteral("ANSWER") } });
    EXPECT_TRUE(found.contains(QStringLiteral("42: row 42 | 420 | the answer")))
            << found.toStdString();
    EXPECT_FALSE(found.contains(QStringLiteral("41:"))) << found.toStdString();
    EXPECT_TRUE(text(QStringLiteral("model_read"),
                     { { QStringLiteral("object"), QStringLiteral("tableView") },
                       { QStringLiteral("find"), QStringLiteral("zzz") } })
                        .contains(QStringLiteral("No row matches.")));

    const QJsonObject r = structured(
            QStringLiteral("model_read"),
            { { QStringLiteral("object"), QStringLiteral("tableModel") }, // the model itself
              { QStringLiteral("rows"), 2 },
              { QStringLiteral("roles"),
                QJsonArray{ QStringLiteral("display"), QStringLiteral("checkState"),
                            QStringLiteral("toolTip") } } });
    const QJsonObject cell = r.value(QStringLiteral("rows"))
                                     .toArray()
                                     .at(1)
                                     .toObject()
                                     .value(QStringLiteral("cells"))
                                     .toArray()
                                     .at(0)
                                     .toObject();
    EXPECT_EQ(cell.value(QStringLiteral("checkState")).toString(), QStringLiteral("checked"));
    EXPECT_EQ(cell.value(QStringLiteral("toolTip")).toString(), QStringLiteral("tip 1"));

    const QString bad =
            text(QStringLiteral("model_read"),
                 { { QStringLiteral("object"), QStringLiteral("tableView") },
                   { QStringLiteral("roles"), QJsonArray{ QStringLiteral("colour") } } });
    EXPECT_TRUE(bad.contains(QStringLiteral("Unknown role 'colour'"))) << bad.toStdString();
    EXPECT_TRUE(bad.contains(QStringLiteral("checkState"))) << bad.toStdString();
}

TEST_F(ModelTest, CompactCellsAreTheirDisplayText)
{
    // Each cell as its text, without {"display": } around it (design 0161); a number too.
    table->setData(table->index(42, 1), 420);
    const QJsonObject r = structured(QStringLiteral("model_read"),
                                     { { QStringLiteral("object"), QStringLiteral("tableView") },
                                       { QStringLiteral("find"), QStringLiteral("answer") },
                                       { QStringLiteral("compact"), true } });
    const QJsonArray rows = r.value(QStringLiteral("rows")).toArray();
    ASSERT_EQ(rows.size(), 1) << QJsonDocument(r).toJson().toStdString();
    EXPECT_EQ(rows.at(0).toObject().value(QStringLiteral("row")).toInt(), 42);
    EXPECT_EQ(rows.at(0).toObject().value(QStringLiteral("cells")).toArray(),
              (QJsonArray{ QStringLiteral("row 42"), QStringLiteral("420"),
                           QStringLiteral("the answer") }));

    const QJsonObject both =
            call(QStringLiteral("model_read"),
                 { { QStringLiteral("object"), QStringLiteral("tableView") },
                   { QStringLiteral("compact"), true },
                   { QStringLiteral("roles"), QJsonArray{ QStringLiteral("toolTip") } } });
    EXPECT_TRUE(both.value(QStringLiteral("isError")).toBool());
    EXPECT_EQ(resultText(both),
              QStringLiteral("'compact' reads only the display text: leave out 'roles', or "
                             "'compact'"));
}

TEST_F(ModelTest, TreesByParentPath)
{
    const QString top = text(QStringLiteral("model_read"),
                             { { QStringLiteral("object"), QStringLiteral("treeView") } });
    EXPECT_TRUE(top.contains(QStringLiteral("2: folder 2  [+2 child rows, collapsed]")))
            << top.toStdString();
    EXPECT_FALSE(top.contains(QStringLiteral("0: folder 0  [+"))) << top.toStdString();
    const QString kids = text(QStringLiteral("model_read"),
                              { { QStringLiteral("object"), QStringLiteral("treeView") },
                                { QStringLiteral("parent"), QJsonArray{ 2 } } });
    EXPECT_TRUE(kids.contains(QStringLiteral("1: file 2.1"))) << kids.toStdString();
    EXPECT_TRUE(text(QStringLiteral("model_read"),
                     { { QStringLiteral("object"), QStringLiteral("treeView") },
                       { QStringLiteral("parent"), QJsonArray{ 7 } } })
                        .contains(QStringLiteral("row 7 doesn't exist")));
}

namespace {

/// @brief A flat model that ignores the parent it is asked about, as Wireshark's packet list
/// does: every row seems to have the model's rows as its children.
class ParentBlindModel : public QAbstractItemModel
{
public:
    using QAbstractItemModel::QAbstractItemModel;
    /// @brief Five rows, whatever the parent.
    int rowCount(const QModelIndex & /*parent*/) const override { return 5; }
    /// @brief One column.
    int columnCount(const QModelIndex & /*parent*/) const override { return 1; }
    /// @brief An index for (row, column), whatever the parent.
    QModelIndex index(int row, int column, const QModelIndex & /*parent*/) const override
    {
        return createIndex(row, column);
    }
    /// @brief Every index is at the top.
    QModelIndex parent(const QModelIndex & /*child*/) const override { return { }; }
    /// @brief "packet N".
    QVariant data(const QModelIndex &index, int role) const override
    {
        return role == Qt::DisplayRole ? QVariant(QStringLiteral("packet %1").arg(index.row()))
                                       : QVariant();
    }
};

} // namespace

TEST_F(ModelTest, RolesEveryCellRepeatsAreNamedInTheMessage)
{
    // Design 0040: a model that answers the row's roles in every cell gets a hint.
    auto *parts = new QStandardItemModel(2, 2, page.get());
    parts->setObjectName(QStringLiteral("partsModel"));
    parts->setItemRoleNames({ { Qt::DisplayRole, "display" }, { Qt::UserRole + 1, "sku" } });
    for (int r = 0; r < 2; ++r) {
        for (int c = 0; c < 2; ++c) {
            parts->setData(parts->index(r, c), QStringLiteral("%1,%2").arg(r).arg(c));
            parts->setData(parts->index(r, c), QStringLiteral("S-%1").arg(r), Qt::UserRole + 1);
        }
    }
    const auto message = [&](const QJsonObject &args) {
        return call(QStringLiteral("model_read"), args)
                .value(QStringLiteral("structuredContent"))
                .toObject()
                .value(QStringLiteral("$message"))
                .toString();
    };
    const QString hint = message({ { QStringLiteral("object"), QStringLiteral("partsModel") } });
    EXPECT_TRUE(hint.contains(QStringLiteral("Every cell repeats its row's sku: give \"roles\"")))
            << hint.toStdString();
    // Not when the roles were chosen, nor for roles that differ between cells.
    EXPECT_FALSE(message({ { QStringLiteral("object"), QStringLiteral("partsModel") },
                           { QStringLiteral("roles"), QJsonArray{ QStringLiteral("sku") } } })
                         .contains(QStringLiteral("repeats")));
    EXPECT_FALSE(message({ { QStringLiteral("object"), QStringLiteral("tableView") } })
                         .contains(QStringLiteral("repeats")));
}

TEST_F(ModelTest, FlatModelsThatIgnoreTheirParentHaveNoChildren)
{
    auto *blind = new ParentBlindModel(page.get());
    auto *view = new QTreeView(page.get());
    view->setObjectName(QStringLiteral("packetView"));
    view->setModel(blind);
    const QString t = text(QStringLiteral("model_read"),
                           { { QStringLiteral("object"), QStringLiteral("packetView") } });
    EXPECT_TRUE(t.contains(QStringLiteral("4: packet 4"))) << t.toStdString();
    EXPECT_FALSE(t.contains(QStringLiteral("child rows"))) << t.toStdString();
    const QJsonObject s =
            structured(QStringLiteral("model_read"),
                       { { QStringLiteral("object"), QStringLiteral("packetView") } });
    for (const auto &row : s.value(QStringLiteral("rows")).toArray())
        EXPECT_FALSE(row.toObject().contains(QStringLiteral("children")));
}

TEST_F(ModelTest, ClickReportNamesTheViewAViewportBelongsTo)
{
    tableView->horizontalHeader()->setObjectName(QStringLiteral("tableHeader"));
    const QString t = text(QStringLiteral("input_click"),
                           { { QStringLiteral("object"), QStringLiteral("tableHeader") },
                             { QStringLiteral("settleMs"), 0 } });
    EXPECT_TRUE(t.contains(QStringLiteral("qt_scrollarea_viewport of ")
                           + ObjectTree::describeBrief(tableView->horizontalHeader())))
            << t.toStdString();
}

TEST_F(ModelTest, LocatesAHeaderSectionAndTheClickReportNamesIt)
{
    const QJsonObject where =
            structured(QStringLiteral("model_locate"),
                       { { QStringLiteral("object"), QStringLiteral("tableView") },
                         { QStringLiteral("header"), QStringLiteral("horizontal") },
                         { QStringLiteral("column"), 1 } });
    ASSERT_TRUE(where.contains(QStringLiteral("centerX")))
            << QJsonDocument(where).toJson().toStdString();
    const QHeaderView *header = tableView->horizontalHeader();
    const QPoint inHeader =
            header->viewport()->mapFrom(page.get(),
                                        QPointF(where.value(QStringLiteral("centerX")).toDouble(),
                                                where.value(QStringLiteral("centerY")).toDouble())
                                                .toPoint());
    EXPECT_EQ(header->logicalIndexAt(inHeader), 1);

    const QString t = text(QStringLiteral("input_click"),
                           { { QStringLiteral("window"), where.value(QStringLiteral("window")) },
                             { QStringLiteral("x"), where.value(QStringLiteral("centerX")) },
                             { QStringLiteral("y"), where.value(QStringLiteral("centerY")) },
                             { QStringLiteral("settleMs"), 0 } });
    EXPECT_TRUE(
            t.contains(ObjectTree::describeBrief(header) + QStringLiteral(", section 1 \"Qty\"")))
            << t.toStdString();

    EXPECT_TRUE(text(QStringLiteral("model_locate"),
                     { { QStringLiteral("object"), QStringLiteral("tableView") },
                       { QStringLiteral("header"), QStringLiteral("horizontal") },
                       { QStringLiteral("column"), 9 } })
                        .contains(QStringLiteral("There is no section 9: the header has 3")));
    EXPECT_TRUE(text(QStringLiteral("model_locate"),
                     { { QStringLiteral("object"), QStringLiteral("treeView") },
                       { QStringLiteral("header"), QStringLiteral("vertical") },
                       { QStringLiteral("row"), 0 } })
                        .contains(QStringLiteral("shows no row header")));
    EXPECT_TRUE(text(QStringLiteral("model_locate"),
                     { { QStringLiteral("object"), QStringLiteral("tableView") } })
                        .contains(QStringLiteral("A cell needs 'row'")));
}

TEST_F(ModelTest, ReadsOnlyTheColumnsAskedFor)
{
    const QJsonObject read =
            structured(QStringLiteral("model_read"),
                       { { QStringLiteral("object"), QStringLiteral("tableView") },
                         { QStringLiteral("columns"), QJsonArray{ QStringLiteral("note"), 1 } },
                         { QStringLiteral("find"), QStringLiteral("answer") } });
    EXPECT_EQ(read.value(QStringLiteral("columns")).toArray(), (QJsonArray{ 2, 1 }));
    EXPECT_EQ(read.value(QStringLiteral("headers")).toArray(),
              (QJsonArray{ QStringLiteral("Note"), QStringLiteral("Qty") }));
    const QJsonArray rows = read.value(QStringLiteral("rows")).toArray();
    ASSERT_EQ(rows.size(), 1);
    const QJsonArray cells = rows.at(0).toObject().value(QStringLiteral("cells")).toArray();
    ASSERT_EQ(cells.size(), 2);
    EXPECT_EQ(cells.at(0).toObject().value(QStringLiteral("display")).toString(),
              QStringLiteral("the answer"));
    EXPECT_EQ(cells.at(1).toObject().value(QStringLiteral("display")).toString(),
              QStringLiteral("420"));

    const QString bad =
            text(QStringLiteral("model_read"),
                 { { QStringLiteral("object"), QStringLiteral("tableView") },
                   { QStringLiteral("columns"), QJsonArray{ QStringLiteral("Price") } } });
    EXPECT_TRUE(bad.contains(QStringLiteral(
            "No column \"Price\". The columns are: 0 \"Name\", 1 \"Qty\", 2 \"Note\"")))
            << bad.toStdString();
}

TEST_F(ModelTest, TreeRowsSayWhetherTheyAreExpanded)
{
    treeView->expand(tree->index(2, 0));
    const QString t = text(QStringLiteral("model_read"),
                           { { QStringLiteral("object"), QStringLiteral("treeView") } });
    EXPECT_TRUE(t.contains(QStringLiteral("1: folder 1  [+1 child rows, collapsed]")))
            << t.toStdString();
    EXPECT_TRUE(t.contains(QStringLiteral("2: folder 2  [+2 child rows, expanded]")))
            << t.toStdString();

    // Read from the model itself, nothing knows.
    tree->setObjectName(QStringLiteral("treeModel"));
    const QString direct = text(QStringLiteral("model_read"),
                                { { QStringLiteral("object"), QStringLiteral("treeModel") } });
    EXPECT_TRUE(direct.contains(QStringLiteral("2: folder 2  [+2 child rows]")))
            << direct.toStdString();
}

TEST_F(ModelTest, InvokeTakesACellForAModelIndex)
{
    EXPECT_FALSE(treeView->isExpanded(tree->index(1, 0)));
    const QString t = text(QStringLiteral("object_invoke"),
                           { { QStringLiteral("object"), QStringLiteral("treeView") },
                             { QStringLiteral("method"), QStringLiteral("expand") },
                             { QStringLiteral("args"),
                               QJsonArray{ QJsonObject{ { QStringLiteral("row"), 1 } } } } });
    EXPECT_TRUE(t.startsWith(QStringLiteral("Invoked expand(QModelIndex)"))) << t.toStdString();
    EXPECT_TRUE(treeView->isExpanded(tree->index(1, 0)));

    // A child, by its parent path.
    text(QStringLiteral("object_invoke"),
         { { QStringLiteral("object"), QStringLiteral("treeView") },
           { QStringLiteral("method"), QStringLiteral("setCurrentIndex") },
           { QStringLiteral("args"),
             QJsonArray{ QJsonObject{ { QStringLiteral("row"), 1 },
                                      { QStringLiteral("parent"), QJsonArray{ 2 } } } } } });
    EXPECT_EQ(treeView->currentIndex(), tree->index(1, 0, tree->index(2, 0)));

    const QString outside = text(QStringLiteral("object_invoke"),
                                 { { QStringLiteral("object"), QStringLiteral("treeView") },
                                   { QStringLiteral("method"), QStringLiteral("expand") },
                                   { QStringLiteral("args"),
                                     QJsonArray{ QJsonObject{ { QStringLiteral("row"), 7 } } } } });
    EXPECT_TRUE(outside.contains(
            QStringLiteral("Cell (7, 0) is outside the model: 3 row(s) x 1 column(s)")))
            << outside.toStdString();
}

TEST_F(ModelTest, AnIndexIsWrittenAsACell)
{
    // Design 0082: the cell object_invoke takes, with its model.
    const QString treeId = ObjectTree::idFor(tree);
    const QJsonObject top = ObjectTree::variantToJson(tree->index(1, 0)).toObject();
    EXPECT_EQ(top,
              (QJsonObject{ { QStringLiteral("row"), 1 },
                            { QStringLiteral("column"), 0 },
                            { QStringLiteral("model"), treeId } }));
    const QJsonObject child =
            ObjectTree::variantToJson(QPersistentModelIndex(tree->index(1, 0, tree->index(2, 0))))
                    .toObject();
    EXPECT_EQ(child,
              (QJsonObject{ { QStringLiteral("row"), 1 },
                            { QStringLiteral("column"), 0 },
                            { QStringLiteral("parent"), QJsonArray{ 2 } },
                            { QStringLiteral("model"), treeId } }));
    EXPECT_TRUE(ObjectTree::variantToJson(QModelIndex()).isNull());

    // A proxy's index is the proxy's row, and says so.
    QSortFilterProxyModel proxy;
    proxy.setSourceModel(table);
    proxy.sort(1, Qt::DescendingOrder);
    const QJsonObject proxied = ObjectTree::variantToJson(proxy.index(0, 1)).toObject();
    EXPECT_EQ(proxied.value(QStringLiteral("row")).toInt(), 0);
    EXPECT_EQ(proxied.value(QStringLiteral("model")).toString(), ObjectTree::idFor(&proxy));

    // Passed back to object_invoke as it is.
    text(QStringLiteral("object_invoke"),
         { { QStringLiteral("object"), QStringLiteral("treeView") },
           { QStringLiteral("method"), QStringLiteral("setCurrentIndex") },
           { QStringLiteral("args"), QJsonArray{ child } } });
    EXPECT_EQ(treeView->currentIndex(), tree->index(1, 0, tree->index(2, 0)));
}

TEST_F(ModelTest, ASelectionIsWrittenAsRanges)
{
    QItemSelection selection;
    selection.select(table->index(2, 0), table->index(5, 2));
    selection.select(table->index(8, 1), table->index(8, 1));
    const QJsonArray ranges = ObjectTree::variantToJson(QVariant::fromValue(selection)).toArray();
    ASSERT_EQ(ranges.size(), 2);
    EXPECT_EQ(ranges.at(0).toObject(),
              (QJsonObject{ { QStringLiteral("top"), 2 },
                            { QStringLiteral("left"), 0 },
                            { QStringLiteral("bottom"), 5 },
                            { QStringLiteral("right"), 2 },
                            { QStringLiteral("model"), ObjectTree::idFor(table) } }));

    QItemSelection many;
    for (int r = 0; r < 60; ++r) // one range each: select() doesn't merge them
        many.select(table->index(r, 0), table->index(r, 0));
    const QJsonArray capped = ObjectTree::variantToJson(QVariant::fromValue(many)).toArray();
    ASSERT_EQ(capped.size(), 51);
    EXPECT_EQ(capped.last().toObject(), (QJsonObject{ { QStringLiteral("more"), 10 } }));
}

TEST_F(ModelTest, ASignalsCellIsTheOneAtItsEmission)
{
    // The cell is written when the signal comes, so removing the rows afterwards neither
    // changes it nor leaves the trace reading a stale index (design 0082).
    tree->setObjectName(QStringLiteral("treeModel"));
    const QJsonObject w =
            structured(QStringLiteral("signal_watch"),
                       { { QStringLiteral("object"), QStringLiteral("treeModel") },
                         { QStringLiteral("signal"), QStringLiteral("rowsInserted") } });
    ASSERT_TRUE(w.contains(QStringLiteral("watch"))) << QJsonDocument(w).toJson().toStdString();
    tree->item(2)->appendRow(new QStandardItem(QStringLiteral("file 2.2")));
    tree->removeRows(0, 3);
    const QJsonObject read = structured(
            QStringLiteral("event_read"),
            { { QStringLiteral("sources"), QJsonArray{ QStringLiteral("signals") } },
              { QStringLiteral("sinceSequence"), w.value(QStringLiteral("lastSequence")) } });
    const QJsonArray events = read.value(QStringLiteral("events")).toArray();
    ASSERT_FALSE(events.isEmpty()) << QJsonDocument(read).toJson().toStdString();
    const QJsonArray args = events.first()
                                    .toObject()
                                    .value(QStringLiteral("data"))
                                    .toObject()
                                    .value(QStringLiteral("arguments"))
                                    .toArray();
    ASSERT_EQ(args.size(), 3);
    EXPECT_EQ(args.at(0).toObject(),
              (QJsonObject{ { QStringLiteral("row"), 2 },
                            { QStringLiteral("column"), 0 },
                            { QStringLiteral("model"), ObjectTree::idFor(tree) } }));
    EXPECT_EQ(args.at(1).toInt(), 2);
}

TEST_F(ModelTest, ComboBoxesAndNonModels)
{
    EXPECT_TRUE(text(QStringLiteral("model_read"),
                     { { QStringLiteral("object"), QStringLiteral("combo") } })
                        .contains(QStringLiteral("2: large")));
    // A widget: no Qt Quick advice (Dolphin's KFileItemModel got it, and qml_eval).
    const QString notAModel = text(QStringLiteral("model_read"),
                                   { { QStringLiteral("object"), QStringLiteral("button") } });
    EXPECT_TRUE(notAModel.contains(QStringLiteral("is not a QAbstractItemModel")))
            << notAModel.toStdString();
    EXPECT_FALSE(notAModel.contains(QStringLiteral("Qt Quick"))) << notAModel.toStdString();
    EXPECT_FALSE(notAModel.contains(QStringLiteral("qml_eval"))) << notAModel.toStdString();
    EXPECT_TRUE(fails(QStringLiteral("model_read"),
                      { { QStringLiteral("object"), QStringLiteral("nobody") } }));
}

TEST_F(ModelTest, LocateScrollsAndClicks)
{
    // Row 90 is far below the visible part.
    EXPECT_TRUE(fails(QStringLiteral("model_locate"),
                      { { QStringLiteral("object"), QStringLiteral("tableView") },
                        { QStringLiteral("row"), 90 },
                        { QStringLiteral("scroll"), false } }));
    const QJsonObject cell = structured(QStringLiteral("model_locate"),
                                        { { QStringLiteral("object"), QStringLiteral("tableView") },
                                          { QStringLiteral("row"), 90 },
                                          { QStringLiteral("column"), 1 } });
    ASSERT_TRUE(cell.contains(QStringLiteral("centerX")))
            << QJsonDocument(cell).toJson().toStdString();
    EXPECT_EQ(cell.value(QStringLiteral("window")).toString(), ObjectTree::idFor(page.get()));

    text(QStringLiteral("input_click"),
         { { QStringLiteral("window"), cell.value(QStringLiteral("window")) },
           { QStringLiteral("x"), cell.value(QStringLiteral("centerX")) },
           { QStringLiteral("y"), cell.value(QStringLiteral("centerY")) } });
    EXPECT_EQ(tableView->currentIndex(), table->index(90, 1));

    EXPECT_TRUE(text(QStringLiteral("model_locate"),
                     { { QStringLiteral("object"), QStringLiteral("tableView") },
                       { QStringLiteral("row"), 500 } })
                        .contains(QStringLiteral("There is no cell")));
    EXPECT_TRUE(text(QStringLiteral("model_locate"),
                     { { QStringLiteral("object"), QStringLiteral("tableModel") },
                       { QStringLiteral("row"), 1 } })
                        .contains(QStringLiteral("give the view")));
    // A child row of a collapsed tree item is not shown.
    EXPECT_TRUE(fails(QStringLiteral("model_locate"),
                      { { QStringLiteral("object"), QStringLiteral("treeView") },
                        { QStringLiteral("parent"), QJsonArray{ 2 } },
                        { QStringLiteral("row"), 0 },
                        { QStringLiteral("scroll"), false } }));
}

TEST_F(GuiTest, QuickViewsWithCppModels)
{
    QStringListModel names(
            { QStringLiteral("alpha"), QStringLiteral("beta"), QStringLiteral("gamma") });
    QStandardItemModel grid(2, 2);
    grid.setItemRoleNames({ { Qt::DisplayRole, "display" }, { Qt::UserRole + 1, "price" } });
    for (int r = 0; r < 2; ++r) {
        for (int c = 0; c < 2; ++c) {
            auto *item = new QStandardItem(QStringLiteral("%1,%2").arg(r).arg(c));
            item->setData(r * 10 + c, Qt::UserRole + 1);
            grid.setItem(r, c, item);
        }
    }
    QQmlComponent component(&engine);
    component.setData(
            "import QtQuick\nItem { width: 300; height: 200\n"
            "  ListView { objectName: 'qlist'; width: 100; height: 200\n"
            "    delegate: Text { required property string display; text: display; height: 20 } }\n"
            "  TableView { objectName: 'qtable'; x: 120; width: 180; height: 200\n"
            "    delegate: Rectangle { implicitWidth: 60; implicitHeight: 20 } } }",
            QUrl());
    const std::unique_ptr<QObject> root(component.create());
    ASSERT_TRUE(root) << component.errorString().toStdString();
    auto *item = qobject_cast<QQuickItem *>(root.get());
    item->setParentItem(quick->contentItem());
    auto *qlist = item->findChild<QObject *>(QStringLiteral("qlist"));
    auto *qtable = item->findChild<QObject *>(QStringLiteral("qtable"));
    qlist->setProperty("model", QVariant::fromValue<QObject *>(&names));
    qtable->setProperty("model", QVariant::fromValue<QObject *>(&grid));
    // No wait for the views to create their delegates: the tools must not need one.

    const auto rows = [&](const QString &object) {
        return call(QStringLiteral("model_read"), { { QStringLiteral("object"), object } })
                .value(QStringLiteral("structuredContent"))
                .toObject()
                .value(QStringLiteral("rows"))
                .toArray();
    };
    const auto cell = [](const QJsonArray &read, int row, int column) {
        return read.at(row)
                .toObject()
                .value(QStringLiteral("cells"))
                .toArray()
                .at(column)
                .toObject();
    };
    EXPECT_EQ(cell(rows(QStringLiteral("qlist")), 1, 0).value(QStringLiteral("display")),
              QJsonValue(QStringLiteral("beta")));
    const QJsonObject oneOne = cell(rows(QStringLiteral("qtable")), 1, 1);
    EXPECT_EQ(oneOne.value(QStringLiteral("display")), QJsonValue(QStringLiteral("1,1")));
    EXPECT_EQ(oneOne.value(QStringLiteral("price")), QJsonValue(11)); // the model's own role too

    const QJsonObject inList = call(QStringLiteral("model_locate"),
                                    { { QStringLiteral("object"), QStringLiteral("qlist") },
                                      { QStringLiteral("row"), 2 } })
                                       .value(QStringLiteral("structuredContent"))
                                       .toObject();
    EXPECT_EQ(inList.value(QStringLiteral("y")).toDouble(), 40); // third 20-pixel delegate
    const QJsonObject inTable = call(QStringLiteral("model_locate"),
                                     { { QStringLiteral("object"), QStringLiteral("qtable") },
                                       { QStringLiteral("row"), 1 },
                                       { QStringLiteral("column"), 1 } })
                                        .value(QStringLiteral("structuredContent"))
                                        .toObject();
    EXPECT_EQ(inTable.value(QStringLiteral("x")).toDouble(), 180); // 120 + one 60-pixel column
    EXPECT_EQ(inTable.value(QStringLiteral("y")).toDouble(), 20);

    // A Qt Quick view whose model isn't a QAbstractItemModel gets the Qt Quick advice.
    qlist->setProperty("model", 3);
    const QString numbers = text(QStringLiteral("model_read"),
                                 { { QStringLiteral("object"), QStringLiteral("qlist") } });
    EXPECT_TRUE(numbers.contains(QStringLiteral("for a Qt Quick view"))) << numbers.toStdString();
    EXPECT_TRUE(numbers.contains(QStringLiteral("qml_eval"))) << numbers.toStdString();
}

TEST_F(GuiTest, QuickTreeViewRowsSayWhetherTheyAreExpanded)
{
    QStandardItemModel tree;
    for (int r = 0; r < 2; ++r) {
        auto *top = new QStandardItem(QStringLiteral("folder %1").arg(r));
        top->appendRow(new QStandardItem(QStringLiteral("file %1").arg(r)));
        tree.appendRow(top);
    }
    QQmlComponent component(&engine);
    component.setData("import QtQuick\nTreeView { objectName: 'qtree'; width: 200; height: 200\n"
                      "  delegate: Rectangle { implicitWidth: 200; implicitHeight: 20 } }",
                      QUrl());
    const std::unique_ptr<QObject> root(component.create());
    ASSERT_TRUE(root) << component.errorString().toStdString();
    qobject_cast<QQuickItem *>(root.get())->setParentItem(quick->contentItem());
    root->setProperty("model", QVariant::fromValue<QObject *>(&tree));
    ASSERT_TRUE(QMetaObject::invokeMethod(root.get(), "expand", Q_ARG(int, 1)));

    const QJsonArray rows = call(QStringLiteral("model_read"),
                                 { { QStringLiteral("object"), QStringLiteral("qtree") } })
                                    .value(QStringLiteral("structuredContent"))
                                    .toObject()
                                    .value(QStringLiteral("rows"))
                                    .toArray();
    ASSERT_EQ(rows.size(), 2);
    for (int r = 0; r < 2; ++r) {
        const QJsonObject row = rows.at(r).toObject();
        EXPECT_EQ(row.value(QStringLiteral("children")).toInt(), 1);
        EXPECT_EQ(row.value(QStringLiteral("expanded")).toBool(), r == 1);
    }
}

TEST_F(GuiTest, QuickTableViewScrollsRowsIntoView)
{
    // Regression: TableView's "Contain" is 0x2000, not ListView's 4 (which is AlignHCenter there).
    QStandardItemModel rows(100, 2);
    for (int r = 0; r < 100; ++r) {
        for (int c = 0; c < 2; ++c)
            rows.setItem(r, c, new QStandardItem(QStringLiteral("%1,%2").arg(r).arg(c)));
    }
    QQmlComponent component(&engine);
    component.setData(
            "import QtQuick\nTableView { objectName: 'tall'; width: 120; height: 100; clip: true\n"
            "  delegate: Rectangle { implicitWidth: 60; implicitHeight: 20 } }",
            QUrl());
    const std::unique_ptr<QObject> view(component.create());
    ASSERT_TRUE(view) << component.errorString().toStdString();
    qobject_cast<QQuickItem *>(view.get())->setParentItem(quick->contentItem());
    view->setProperty("model", QVariant::fromValue<QObject *>(&rows));
    // No wait: the view has not laid out its new model yet, and model_locate must cope with
    // that (an agent can ask right after the model changes). A fixed wait here hid that, and
    // made the test fail now and then on slow machines.

    const QJsonObject r = call(QStringLiteral("model_locate"),
                               { { QStringLiteral("object"), QStringLiteral("tall") },
                                 { QStringLiteral("row"), 80 } });
    ASSERT_FALSE(r.value(QStringLiteral("isError")).toBool()) << resultText(r).toStdString();
    const double y = r.value(QStringLiteral("structuredContent"))
                             .toObject()
                             .value(QStringLiteral("y"))
                             .toDouble();
    EXPECT_GE(y, 0);
    EXPECT_LE(y, 80); // inside the 100-pixel view, not 1600 pixels down
}

// Design 0092: a long cell is cut to fit the reply, and the reply says how to read it.
TEST_F(ModelTest, ALongCellIsCut)
{
    table->item(3, 2)->setText(QString(5000, QLatin1Char('n')));
    const QJsonObject args{ { QStringLiteral("object"), QStringLiteral("tableView") },
                            { QStringLiteral("rows"), 5 } };
    const QString t = text(QStringLiteral("model_read"), args);
    EXPECT_TRUE(t.contains(QStringLiteral("Long cells are cut to fit the reply")))
            << t.toStdString();
    const QJsonObject s = structured(QStringLiteral("model_read"), args);
    const QString cell = s.value(QStringLiteral("rows"))
                                 .toArray()
                                 .at(3)
                                 .toObject()
                                 .value(QStringLiteral("cells"))
                                 .toArray()
                                 .at(2)
                                 .toObject()
                                 .value(QStringLiteral("display"))
                                 .toString();
    EXPECT_TRUE(cell.endsWith(QStringLiteral("(5000 characters)"))) << cell.left(80).toStdString();
    EXPECT_LT(cell.size(), 2100);
}
