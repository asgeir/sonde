/// @file modeltools.cpp
/// @brief The model_read / model_locate tools: the data in item models, and where cells are shown.

#include "itemviews_p.h"
#include "tablerows_p.h"
#include "modelargs_p.h"
#include "server_p.h"
#include "valuebudget_p.h"

#include <sonde/guiintegration.h>
#include <sonde/guitools.h>
#include <sonde/objecttree.h>
#include <sonde/schema.h>

#include <QtCore/QAbstractItemModel>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QThread>
#include <QtGui/QWindow>

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <optional>

namespace Sonde {

using namespace ObjectTree;

namespace {

/// @brief The built-in roles, by the names the tool accepts.
const std::array<std::pair<QLatin1StringView, int>, 8> &standardRoles()
{
    static const std::array<std::pair<QLatin1StringView, int>, 8> roles{ {
            { QLatin1StringView("display"), Qt::DisplayRole },
            { QLatin1StringView("edit"), Qt::EditRole },
            { QLatin1StringView("toolTip"), Qt::ToolTipRole },
            { QLatin1StringView("statusTip"), Qt::StatusTipRole },
            { QLatin1StringView("whatsThis"), Qt::WhatsThisRole },
            { QLatin1StringView("checkState"), Qt::CheckStateRole },
            { QLatin1StringView("decoration"), Qt::DecorationRole },
            { QLatin1StringView("textAlignment"), Qt::TextAlignmentRole },
    } };
    return roles;
}

/// @brief A role (built-in or from the model's roleNames()), and its name.
struct Role
{
    int role; ///< Role number.
    QString name; ///< Its name in the output.
};

/// @brief The role called @p name (built-in or one of @p names), or -1.
int roleByName(const QString &name, const QHash<int, QByteArray> &names)
{
    for (const auto &[n, value] : standardRoles()) {
        if (name == n)
            return value;
    }
    for (auto it = names.cbegin(); it != names.cend(); ++it) {
        if (QString::fromUtf8(it.value()) == name)
            return it.key();
    }
    return -1;
}

/// @brief Every role name the tool accepts for a model with @p names, for error messages.
QString knownRoles(const QHash<int, QByteArray> &names)
{
    QStringList known;
    for (const auto &[n, value] : standardRoles())
        known << n;
    for (const QByteArray &n : names)
        known << QString::fromUtf8(n);
    known.removeDuplicates();
    return known.join(QStringLiteral(", "));
}

/// @brief The roles to read: those named in @p requested, or by default "display"
///        plus the model's own roles (those at Qt::UserRole and above, as QML models use).
std::optional<QList<Role>> rolesFor(const QAbstractItemModel *model, const QJsonArray &requested,
                                    QString *error)
{
    const QHash<int, QByteArray> names = model->roleNames();
    QList<Role> out;
    if (requested.isEmpty()) {
        out << Role{ Qt::DisplayRole, QStringLiteral("display") };
        for (auto it = names.cbegin(); it != names.cend(); ++it) {
            if (it.key() >= Qt::UserRole)
                out << Role{ it.key(), QString::fromUtf8(it.value()) };
        }
        std::sort(out.begin() + 1, out.end(),
                  [](const Role &a, const Role &b) { return a.role < b.role; });
        return out;
    }
    for (const auto &r : requested) {
        const QString name = r.toString();
        const int role = roleByName(name, names);
        if (role < 0) {
            *error = QStringLiteral("Unknown role '%1'. Roles: %2").arg(name, knownRoles(names));
            return std::nullopt;
        }
        out << Role{ role, name };
    }
    return out;
}

/// @brief A cell value as JSON; check states by name, decorations described rather than encoded.
QJsonValue cellJson(const QVariant &v, int role, ValueBudget &budget)
{
    if (!v.isValid())
        return QJsonValue::Null;
    if (role == Qt::CheckStateRole) {
        static const std::array<const char *, 3> states{ "unchecked", "partial", "checked" };
        const int s = v.toInt();
        return s >= 0 && s < 3
                ? QJsonValue(QString::fromLatin1(states.at(static_cast<std::size_t>(s))))
                : QJsonValue(s);
    }
    if (role == Qt::DecorationRole)
        return QStringLiteral("<%1>").arg(QString::fromLatin1(v.metaType().name()));
    return variantToJson(v, budget);
}

QAbstractItemModel *modelOf(QObject *o, QString *error);

/// @brief The model named by @p spec (a model, or a view or combo box showing one), with the
///        object it was found through. @return The model, or nullptr with @p error set.
QAbstractItemModel *resolveModel(const QString &spec, QObject **view, QString *error)
{
    const auto found = find(spec);
    if (!found) {
        *error = found.error().message;
        return nullptr;
    }
    QAbstractItemModel *model = modelOf(*found, error);
    if (model)
        *view = *found;
    return model;
}

/// @brief The model @p o is, or the one it shows (see resolveModel()).
/// @return The model, or nullptr with @p error set.
QAbstractItemModel *modelOf(QObject *o, QString *error)
{
    if (o->thread() != QThread::currentThread()) {
        // A model's data is its thread's to read (design 0059).
        *error = QStringLiteral("%1: the model tools read a model from the main thread")
                         .arg(describe(o));
        return nullptr;
    }
    QAbstractItemModel *model = Gui::modelFor(o);
    if (!model) {
        // The Qt Quick advice only for a Qt Quick item: in Dolphin it pointed at qml_eval for
        // a KItemModelBase, a model of its own kind in a widgets application.
        *error = o->inherits("QQuickItem")
                ? QStringLiteral("%1 is not an item model and shows none (for a Qt Quick view, "
                                 "the model must be a QAbstractItemModel, such as a C++ model "
                                 "or a QML ListModel, not a JavaScript array, a number or a "
                                 "list of objects; use qml_eval for those)")
                          .arg(describe(o))
                : QStringLiteral("%1 is not a QAbstractItemModel, nor a view or combo box "
                                 "showing one: the model tools read only those")
                          .arg(describe(o));
        return nullptr;
    }
    return model;
}

/// @brief The index that "parent" (a list of row numbers from the top, column 0 each) names.
std::optional<QModelIndex> parentIndex(const QAbstractItemModel *model, const QJsonArray &path,
                                       QString *error)
{
    QModelIndex parent;
    for (const auto &step : path) {
        const double row = step.toDouble(-1);
        if (row < 0 || row >= model->rowCount(parent)) {
            *error = QStringLiteral("parent: row %1 doesn't exist (there are %2 rows there)")
                             .arg(step.toVariant().toString())
                             .arg(model->rowCount(parent));
            return std::nullopt;
        }
        parent = model->index(static_cast<int>(row), 0, parent);
    }
    return parent;
}

/// @brief A cell's display value as text, for a compact row (design 0161): a number or a
///        bool as it reads, 42 as "42", and a list or a map as its JSON.
QJsonValue compactCell(const QVariant &display, ValueBudget &budget)
{
    QJsonValue v = cellJson(display, Qt::DisplayRole, budget);
    if (v.isString())
        return v;
    if (v.isNull() || v.isUndefined())
        return QString();
    if (v.isArray())
        return QString::fromUtf8(QJsonDocument(v.toArray()).toJson(QJsonDocument::Compact));
    if (v.isObject())
        return QString::fromUtf8(QJsonDocument(v.toObject()).toJson(QJsonDocument::Compact));
    const QString text = display.toString();
    return text.isEmpty() ? QString::number(v.toDouble()) : text;
}

/// @brief The cells of one row as JSON objects {role: value}, or with @p compact as their
///        display text alone (design 0161).
QJsonArray rowCells(const QAbstractItemModel *model, int row, const QList<int> &columns,
                    const QModelIndex &parent, const QList<Role> &roles, ValueBudget &budget,
                    bool compact)
{
    QJsonArray cells;
    for (const int c : columns) {
        const QModelIndex index = model->index(row, c, parent);
        if (compact) {
            cells.append(compactCell(model->data(index, Qt::DisplayRole), budget));
            continue;
        }
        QJsonObject cell;
        for (const Role &r : roles) {
            const QJsonValue v = cellJson(model->data(index, r.role), r.role, budget);
            if (!v.isNull())
                cell.insert(r.name, v);
        }
        cells.append(cell);
    }
    return cells;
}

/// @brief Whether any column of @p row shows @p text (case-insensitive, display role).
bool rowContains(const QAbstractItemModel *model, int row, int columns, const QModelIndex &parent,
                 const QString &text)
{
    for (int c = 0; c < columns; ++c) {
        if (model->data(model->index(row, c, parent), Qt::DisplayRole)
                    .toString()
                    .contains(text, Qt::CaseInsensitive))
            return true;
    }
    return false;
}

/// @brief The rows to show: from 'row' on, or those matching 'find'.
QList<int> selectRows(const QAbstractItemModel *model, const QJsonObject &args,
                      const QModelIndex &parent, int columns, bool *more)
{
    const int rowCount = model->rowCount(parent);
    // rows: 0 reads none, for the count and the headers (tour run 17: it read one).
    const int limit = qBound(0, args.value(QStringLiteral("rows")).toInt(Detail::kDefaultRows),
                             Detail::kMaxRows);
    const QString findText = args.value(QStringLiteral("find")).toString();
    QList<int> rows;
    *more = false;
    if (findText.isEmpty()) {
        const int first = qBound(0, args.value(QStringLiteral("row")).toInt(0), qMax(0, rowCount));
        for (int r = first; r < rowCount && rows.size() < limit; ++r)
            rows << r;
        *more = first + rows.size() < rowCount;
        return rows;
    }
    for (int r = 0; r < qMin(rowCount, Detail::kMaxSearchedRows); ++r) {
        if (!rowContains(model, r, columns, parent, findText))
            continue;
        if (rows.size() == limit) {
            *more = true;
            break;
        }
        rows << r;
    }
    return rows;
}

/// @brief The header labels of @p columns (empty if the model has none).
QJsonArray headerLabels(const QAbstractItemModel *model, const QList<int> &columns)
{
    QJsonArray headers;
    bool any = false;
    for (const int c : columns) {
        const QString h = model->headerData(c, Qt::Horizontal, Qt::DisplayRole).toString();
        any = any || !h.isEmpty();
        headers.append(h);
    }
    return any ? headers : QJsonArray{ };
}

/// @brief Whether @p model answers for a row's children with the rows at @p parent again.
///
/// Some flat models (Wireshark's packet list, for one) ignore the parent in rowCount() and
/// index(), which table and list views tolerate because they only ask about the root. Read
/// naively, every row of such a model has as many "children" as there are rows.
bool mirrorsItsLevel(const QAbstractItemModel *model, const QModelIndex &parent, int rowCount)
{
    if (rowCount < 1)
        return false;
    const QModelIndex first = model->index(0, 0, parent);
    if (!first.isValid() || model->rowCount(first) != rowCount)
        return false;
    const QModelIndex last = model->index(rowCount - 1, 0, parent);
    const QModelIndex firstChild = model->index(0, 0, first);
    const QModelIndex lastChild = model->index(rowCount - 1, 0, first);
    return firstChild.isValid() && lastChild.isValid()
            && model->data(firstChild) == model->data(first)
            && model->data(lastChild) == model->data(last);
}

/// @brief What model_read shows of each row.
struct RowShape
{
    const QList<int> &columns; ///< The columns shown.
    const QList<Role> &roles; ///< The roles read from each cell.
    bool flat; ///< The model ignores parents (see mirrorsItsLevel()): no children.
    bool compact; ///< Each cell as its display text (design 0161).
    ValueBudget &budget; ///< The reply's budget for values (design 0092).
};

/// @brief Row @p r of @p model under @p parent, read through @p view, as JSON.
QJsonObject readRow(const QAbstractItemModel *model, QObject *view, int r,
                    const QModelIndex &parent, const RowShape &shape)
{
    const QJsonArray cells =
            rowCells(model, r, shape.columns, parent, shape.roles, shape.budget, shape.compact);
    const QModelIndex first = model->index(r, 0, parent);
    const int children = !shape.flat && model->hasChildren(first) ? model->rowCount(first) : 0;
    // Only a tree view knows whether a row is open (design 0037).
    std::optional<bool> expanded;
    if (children != 0 && view != model) {
        if (const auto e = Gui::isExpanded(view, first))
            expanded = *e;
    }
    QJsonObject row{ { QStringLiteral("row"), r }, { QStringLiteral("cells"), cells } };
    if (children != 0)
        row.insert(QStringLiteral("children"), children);
    if (expanded)
        row.insert(QStringLiteral("expanded"), *expanded);
    return row;
}

/// @brief The roles every cell of each row in @p rows repeats with the same value, such as
///        a model whose data() answers every role for every column (design 0040). "display"
///        is never one: it is what the cells show.
QStringList repeatedRoles(const QJsonArray &rows)
{
    std::optional<QSet<QString>> repeated;
    for (const auto &r : rows) {
        const QJsonArray cells = r.toObject().value(QStringLiteral("cells")).toArray();
        if (cells.size() < 2)
            return { };
        QSet<QString> same;
        const QJsonObject first = cells.first().toObject();
        for (auto it = first.begin(); it != first.end(); ++it) {
            const bool everywhere = std::all_of(cells.begin(), cells.end(), [&](const auto &c) {
                return c.toObject().value(it.key()) == it.value();
            });
            if (everywhere && it.key() != QLatin1StringView("display"))
                same.insert(it.key());
        }
        repeated = repeated ? repeated->intersect(same) : same;
        if (repeated->isEmpty())
            return { };
    }
    QStringList names = repeated ? repeated->values() : QStringList();
    names.sort();
    return names;
}

/// @brief model_read's result for @p target if its rows come from a provider, or, when
///        @p hasModel is false, from accessibility; std::nullopt otherwise (design 0101).
std::optional<ToolResult> readViewRows(QObject *target, const QJsonObject &args, bool hasModel)
{
    if (!target)
        return std::nullopt;
    Detail::FetchTableRows fetch;
    if (ItemViews::Detail::fromProvider(target, 0, 0)) {
        fetch = [target](int first, int count) {
            return ItemViews::Detail::fromProvider(target, first, count);
        };
    } else if (!hasModel && ItemViews::Detail::fromAccessibility(target, 0, 0)) {
        fetch = [target](int first, int count) {
            return ItemViews::Detail::fromAccessibility(target, first, count);
        };
    } else {
        return std::nullopt;
    }
    if (auto error = Detail::tableRowsArgumentError(target, args))
        return error;
    return Detail::tableRowsResult(target, args, Detail::pickTableRows(args, fetch));
}

/// @brief model_read's error for @p target, which has no model, nor rows from a provider
///        or accessibility: @p error, and how the application can give its rows.
QString noRowsError(const QObject *target, const QString &error)
{
    if (!target || qobject_cast<const QAbstractItemModel *>(target))
        return error;
    return error
            + QStringLiteral(". It gives no rows to screen readers either: the application can "
                             "name its items for them, or give its rows with "
                             "Sonde::ItemViews::addRowsProvider()");
}

/// @brief The model_read tool.
ToolResult modelRead(const QJsonObject &args)
{
    // A rows provider first, then the model, then accessibility (design 0101).
    const auto found = find(args.value(QStringLiteral("object")).toString());
    QObject *const target =
            found && (*found)->thread() == QThread::currentThread() ? *found : nullptr;
    QString error;
    QObject *view = nullptr;
    const QAbstractItemModel *model =
            resolveModel(args.value(QStringLiteral("object")).toString(), &view, &error);
    if (auto result = readViewRows(target, args, model != nullptr))
        return *result;
    if (!model)
        return ToolResult::error(noRowsError(target, error));
    if (auto compactError = Detail::compactArgumentError(args)) {
        return *compactError;
    }
    const bool compact = args.value(QStringLiteral("compact")).toBool();
    const auto parent = parentIndex(model, args.value(QStringLiteral("parent")).toArray(), &error);
    const auto roles = parent
            ? rolesFor(model, args.value(QStringLiteral("roles")).toArray(), &error)
            : std::nullopt;
    if (!parent || !roles)
        return ToolResult::error(error);

    const int rowCount = model->rowCount(*parent);
    const int columnCount = model->columnCount(*parent);
    const auto columns = Detail::chooseColumns(
            [model](int c) {
                return model->headerData(c, Qt::Horizontal, Qt::DisplayRole).toString();
            },
            args.value(QStringLiteral("columns")).toArray(), columnCount, &error);
    if (!columns)
        return ToolResult::error(error);
    const bool someColumns = args.contains(QStringLiteral("columns"));
    bool more = false;
    // 'find' looks in every column, not only those shown.
    const QList<int> rows =
            selectRows(model, args, *parent, qMin(columnCount, Detail::kMaxColumns), &more);
    const QJsonArray headers = headerLabels(model, *columns);

    QStringList lines{ QStringLiteral("%1, %2 row(s) x %3 column(s)%4.")
                               .arg(describeBrief(model))
                               .arg(rowCount)
                               .arg(columnCount)
                               .arg(view != model
                                            ? QStringLiteral(", shown by ") + describeBrief(view)
                                            : QString()) };
    QJsonArray rowsJson;
    const bool flat = mirrorsItsLevel(model, *parent, rowCount);
    ValueBudget budget;
    for (const int r : rows) {
        rowsJson.append(
                readRow(model, view, r, *parent, { *columns, *roles, flat, compact, budget }));
    }
    if (rows.isEmpty()) {
        lines << (args.contains(QStringLiteral("find")) ? QStringLiteral("No row matches.")
                                                        : QStringLiteral("No rows."));
    }
    if (more)
        lines << QStringLiteral("More rows: use 'row' and 'rows' to page, or 'find'.");
    if (budget.wasCut()) {
        lines << QStringLiteral("Long cells are cut to fit the reply: a text after 2000 "
                                "characters, a list after 200 elements, and every cell once the "
                                "reply is full. Read fewer 'rows' at a time for those; one "
                                "cell isn't split.");
    }
    if (!someColumns && columnCount > columns->size())
        lines << QStringLiteral("Only the first %1 columns are shown.").arg(columns->size());
    if (const QStringList same = repeatedRoles(rowsJson);
        !same.isEmpty() && !args.contains(QStringLiteral("roles"))) {
        const QString names = same.size() == 1
                ? same.first()
                : same.mid(0, same.size() - 1).join(QStringLiteral(", ")) + QStringLiteral(" and ")
                        + same.last();
        lines << QStringLiteral("Every cell repeats its row's %1: give \"roles\": "
                                "[\"display\"] (or the roles you want) to leave them out.")
                         .arg(names);
    }

    QJsonObject structured{
        { QStringLiteral("model"), idFor(model) },      { QStringLiteral("rowCount"), rowCount },
        { QStringLiteral("columnCount"), columnCount }, { QStringLiteral("headers"), headers },
        { QStringLiteral("rows"), rowsJson },           { QStringLiteral("more"), more }
    };
    if (someColumns) {
        QJsonArray shown;
        for (const int c : std::as_const(*columns))
            shown << c;
        structured.insert(QStringLiteral("columns"), shown);
    }
    return ToolResult::structured(structured).setMessage(lines.join(QLatin1Char(' ')));
}

ToolResult located(const QString &what, const ScreenRect &where);

/// @brief model_locate for a header section: 'header' is "horizontal" (the section
///        of 'column') or "vertical" (of 'row'), design 0037.
ToolResult locateHeader(const QAbstractItemModel *model, QObject *view, const QJsonObject &args)
{
    const bool horizontal =
            args.value(QStringLiteral("header")).toString() == QLatin1StringView("horizontal");
    const QString key = horizontal ? QStringLiteral("column") : QStringLiteral("row");
    if (!args.contains(key)) {
        return ToolResult::error(
                QStringLiteral("A %1 header section needs '%2'")
                        .arg(horizontal ? QStringLiteral("horizontal") : QStringLiteral("vertical"),
                             key));
    }
    const int section = args.value(key).toInt(-1);
    const Qt::Orientation orientation = horizontal ? Qt::Horizontal : Qt::Vertical;
    const auto where = Gui::headerGeometry(view, orientation, section,
                                           args.value(QStringLiteral("scroll")).toBool(true)
                                                   ? ScrollToCell::Yes
                                                   : ScrollToCell::No);
    if (!where)
        return ToolResult::error(where.error().message);
    return located(QStringLiteral("Header section %1 \"%2\"")
                           .arg(section)
                           .arg(model->headerData(section, orientation).toString()),
                   *where);
}

/// @brief The model_locate tool.
ToolResult modelLocate(const QJsonObject &args)
{
    QString error;
    QObject *view = nullptr;
    const QAbstractItemModel *model =
            resolveModel(args.value(QStringLiteral("object")).toString(), &view, &error);
    if (!model)
        return ToolResult::error(error);
    if (args.contains(QStringLiteral("header"))) {
        if (view == model) {
            return ToolResult::error(QStringLiteral("%1 is a model; give the view that shows it")
                                             .arg(describe(view)));
        }
        return locateHeader(model, view, args);
    }
    const auto parent = parentIndex(model, args.value(QStringLiteral("parent")).toArray(), &error);
    if (!parent)
        return ToolResult::error(error);
    if (!args.contains(QStringLiteral("row")))
        return ToolResult::error(QStringLiteral("A cell needs 'row'"));
    const int row = args.value(QStringLiteral("row")).toInt(-1);
    const int column = args.value(QStringLiteral("column")).toInt(0);
    const QModelIndex index = model->index(row, column, *parent);
    if (!index.isValid()) {
        return ToolResult::error(
                QStringLiteral(
                        "There is no cell (%1, %2): the model has %3 row(s) and %4 column(s) there")
                        .arg(row)
                        .arg(column)
                        .arg(model->rowCount(*parent))
                        .arg(model->columnCount(*parent)));
    }
    if (view == model) {
        return ToolResult::error(
                QStringLiteral("%1 is a model; give the view that shows it").arg(describe(view)));
    }
    const auto where =
            Gui::cellGeometry(view, index,
                              args.value(QStringLiteral("scroll")).toBool(true) ? ScrollToCell::Yes
                                                                                : ScrollToCell::No);
    if (!where) {
        return ToolResult::error(
                QStringLiteral(
                        "Cell (%1, %2) is not shown by %3 (collapsed, filtered out, scrolled away "
                        "with scroll=false, or the view isn't visible)")
                        .arg(row)
                        .arg(column)
                        .arg(describe(view)));
    }
    return located(QStringLiteral("Cell (%1, %2) \"%3\"")
                           .arg(row)
                           .arg(column)
                           .arg(model->data(index).toString()),
                   *where);
}

/// @brief The reply for a cell or header section, @p what, found at @p where.
ToolResult located(const QString &what, const ScreenRect &where)
{
    const auto [window, rect] = where;
    const QPointF c = rect.center();
    const QString windowId = idFor(Gui::objectForWindow(window)); // as the tree shows it
    return ToolResult::structured({ { QStringLiteral("window"), windowId },
                                    { QStringLiteral("x"), rect.x() },
                                    { QStringLiteral("y"), rect.y() },
                                    { QStringLiteral("width"), rect.width() },
                                    { QStringLiteral("height"), rect.height() },
                                    { QStringLiteral("centerX"), c.x() },
                                    { QStringLiteral("centerY"), c.y() } })
            .setMessage(QStringLiteral("%1 is in %2, in window coordinates. Click it with "
                                       "input_click {\"window\": \"%3\", \"x\": %4, \"y\": %5}.")
                                .arg(what, Gui::describeWindow(window), windowId)
                                .arg(c.x())
                                .arg(c.y()));
}

/// @brief The "object" and "parent" properties of model_locate, as model_read's.
QJsonObject commonProperties()
{
    return {
        { QStringLiteral("object"),
          Schema::property(JsonType::String, QStringLiteral("Object spec of a view.")) },
        { QStringLiteral("parent"),
          Schema::arrayProperty(Schema::property(JsonType::Integer, QString()),
                                QStringLiteral("For trees.")) },
    };
}

} // namespace

void installModelTools(Server &server)
{
    // object_invoke takes cells for QModelIndex parameters of views, too (design 0037).
    ModelArgs::setModelResolver(Gui::modelFor);

    // Only for the profiles that list its tools (design 0081).
    ServerPrivate::get(&server)->appendInstructions(
            QStringLiteral("Tables, lists, trees and combo boxes show item models, whose data is "
                           "not in object_inspect: read it with "
                           "model_read (on the view), and find where a cell is on screen with "
                           "model_locate before clicking it."),
            ToolProfile::Observe);

    // Reads port objects' tables too, on their threads (design 0102).
    server.addAsyncTool(Detail::modelReadDefinition(), [&server](const ToolCall &call) {
        if (Detail::readPortRows(call, server))
            return;
        const ToolResult result = modelRead(call.arguments());
        ServerPrivate::get(&server)->lastGuiTickMs = ServerPrivate::nowMs(); // as addTool()
        call.finish(result);
    });

    ToolDefinition locate;
    locate.name = QStringLiteral("model_locate");
    locate.title = QStringLiteral("Locate a cell");
    locate.description = QStringLiteral(
            "Where a cell of a view is on screen, in window coordinates, for input_click and "
            "input_drag.");
    QJsonObject locateProps = commonProperties();
    locateProps.insert(QStringLiteral("row"),
                       Schema::property(JsonType::Integer, QStringLiteral("Row.")));
    locateProps.insert(
            QStringLiteral("header"),
            Schema::enumProperty({ QStringLiteral("horizontal"), QStringLiteral("vertical") },
                                 QStringLiteral("A header section instead.")));
    locateProps.insert(QStringLiteral("column"),
                       Schema::property(JsonType::Integer, QStringLiteral("Column.")));
    locateProps.insert(
            QStringLiteral("scroll"),
            Schema::property(JsonType::Boolean, QStringLiteral("Scroll it into view first.")));
    locate.inputSchema = Schema::object(locateProps, { QStringLiteral("object") });
    server.addTool(locate, modelLocate);
}

} // namespace Sonde
