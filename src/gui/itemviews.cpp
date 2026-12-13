#include <sonde/itemviews.h>

#include <sonde/guiintegration.h>
#include <sonde/objecttree.h>

#include "itemviews_p.h"
#include "threadcheck_p.h"

#include <QtCore/QList>
#include <QtCore/QPair>
#include <QtGui/QWindow>

#if QT_CONFIG(accessibility)
#  include <QtGui/QAccessible>
#endif

#include <algorithm>
#include <utility>

namespace Sonde::ItemViews {

namespace {

/// @brief The registered rows providers, by key, in the order they were added. Never
///        destroyed: an application may remove its provider from a destructor at exit.
QList<QPair<QString, RowsProvider>> &providers()
{
    static auto *list = new QList<QPair<QString, RowsProvider>>;
    return *list;
}

/// @brief How many levels below a view's own accessible interface a list is looked for:
///        a scroll area's list is its one child (Dolphin's is).
constexpr int kMaxListDepth = 3;

/// @brief How deep below a window's interface items are looked for, for a view with no
///        interface of its own.
constexpr int kMaxItemDepth = 8;

/// @brief How many interfaces below a window's are looked at, at most, for the same.
constexpr int kMaxVisited = 5000;

} // namespace

void addRowsProvider(const QString &key, RowsProvider provider)
{
    SONDE_CHECK_GUI_THREAD();
    if (!provider) {
        removeRowsProvider(key);
        return;
    }
    for (auto &entry : providers()) {
        if (entry.first == key) {
            entry.second = std::move(provider);
            return;
        }
    }
    providers().append({ key, std::move(provider) });
}

void removeRowsProvider(const QString &key)
{
    SONDE_CHECK_GUI_THREAD();
    providers().removeIf([&key](const auto &entry) { return entry.first == key; });
}

namespace Detail {

std::optional<ViewRows> fromProvider(QObject *view, int first, int count)
{
    SONDE_CHECK_GUI_THREAD();
    // A copy (shared, so cheap): a provider may add or remove providers as it runs.
    const auto all = providers();
    for (const auto &[key, provider] : all) {
        Q_UNUSED(key);
        const std::optional<Rows> rows = provider(view, first, count);
        if (!rows)
            continue;
        // The provider's rectangles are in the view's coordinates; the tools take the window's.
        const auto where = Gui::objectGeometry(view);
        ViewRows out;
        out.source = Source::Provider;
        out.total = rows->total;
        out.headers = rows->headers;
        out.columns = static_cast<int>(qMax<qsizetype>(1, rows->headers.size()));
        for (const Row &row : rows->rows) {
            WindowRow w{ row.cells, std::nullopt, row.selected, row.current, row.data };
            if (!row.rect.isEmpty() && where)
                w.rect = row.rect.translated(where->rect.topLeft());
            out.columns = static_cast<int>(qMax<qsizetype>(out.columns, row.cells.size()));
            out.rows << w;
        }
        return out;
    }
    return std::nullopt;
}

#if QT_CONFIG(accessibility)

namespace {

/// @brief Whether @p a is a list, tree or table: all its children are its rows.
bool isRowsRole(const QAccessibleInterface *a)
{
    const QAccessible::Role role = a->role();
    return role == QAccessible::List || role == QAccessible::Tree || role == QAccessible::Table;
}

/// @brief Whether @p a is a row: a list or tree item.
bool isItem(const QAccessibleInterface *a)
{
    return a && (a->role() == QAccessible::ListItem || a->role() == QAccessible::TreeItem);
}

/// @brief Whether @p a holds rows: a list, tree or table with children.
bool holdsRows(const QAccessibleInterface *a)
{
    return isRowsRole(a) && a->childCount() > 0;
}

/// @brief @p a, or the first interface below it, breadth first, that holds rows.
QAccessibleInterface *rowsInterface(QAccessibleInterface *a)
{
    QList<QPair<QAccessibleInterface *, int>> queue{ { a, 0 } };
    for (qsizetype i = 0; i < queue.size(); ++i) {
        const auto [at, depth] = queue.at(i);
        if (holdsRows(at))
            return at;
        if (depth == kMaxListDepth)
            continue;
        for (int c = 0; c < at->childCount(); ++c) {
            if (QAccessibleInterface *child = at->child(c))
                queue.append({ child, depth + 1 });
        }
    }
    return nullptr;
}

/// @brief How model_read names list @p list, found inside @p view (a scroll area's, say):
///        as the tree names it, or by its kind and accessible name.
QString innerListName(const QAccessibleInterface *list, const QObject *view)
{
    if (const QObject *inner = list->object(); inner && inner != view)
        return ObjectTree::describeBrief(inner);
    QString kind = QStringLiteral("list");
    if (list->role() == QAccessible::Table) {
        kind = QStringLiteral("table");
    } else if (list->role() == QAccessible::Tree) {
        kind = QStringLiteral("tree");
    }
    const QString name = list->text(QAccessible::Name);
    if (name.isEmpty())
        return QStringLiteral("a %1 with no name").arg(kind);
    return QStringLiteral("the %1 '%2'").arg(kind, name);
}

/// @brief @p a's rectangle in @p window's coordinates, or nothing if it isn't shown.
std::optional<QRectF> windowRect(const QAccessibleInterface *a, const QWindow *window)
{
    const QRect r = a->rect();
    if (!window || r.isEmpty() || a->state().invisible)
        return std::nullopt;
    return QRectF(window->mapFromGlobal(r.topLeft()), r.size());
}

/// @brief The state of @p a a person would see, as data, with its description.
void addState(WindowRow &row, const QAccessibleInterface *a)
{
    const QAccessible::State s = a->state();
    row.selected = s.selected;
    row.current = s.focused;
    if (const QString d = a->text(QAccessible::Description).trimmed(); !d.isEmpty())
        row.data.insert(QStringLiteral("description"), d);
    if (s.checkable)
        row.data.insert(QStringLiteral("checked"), static_cast<bool>(s.checked));
    if (s.expandable)
        row.data.insert(QStringLiteral("expanded"), static_cast<bool>(s.expanded));
}

/// @brief Rows of a table interface: its rows and columns, the cells' names.
ViewRows tableRows(const QAccessibleTableInterface *table, const QWindow *window, int first,
                   int count)
{
    ViewRows out;
    out.source = Source::Accessibility;
    out.total = table->rowCount();
    out.columns = qMax(1, table->columnCount());
    for (int c = 0; c < table->columnCount(); ++c)
        out.headers << table->columnDescription(c);
    if (std::all_of(out.headers.cbegin(), out.headers.cend(),
                    [](const QString &h) { return h.isEmpty(); })) {
        out.headers.clear();
    }
    for (int r = first; r < out.total && out.rows.size() < count; ++r) {
        WindowRow row;
        for (int c = 0; c < table->columnCount(); ++c) {
            const QAccessibleInterface *cell = table->cellAt(r, c);
            row.cells << (cell ? cell->text(QAccessible::Name) : QString());
            if (!cell)
                continue;
            if (const auto rect = windowRect(cell, window))
                row.rect = row.rect ? row.rect->united(*rect) : *rect;
            row.current = row.current || cell->state().focused;
        }
        row.selected = table->isRowSelected(r);
        out.rows << row;
    }
    return out;
}

/// @brief A row for list or tree item @p item.
WindowRow itemRow(const QAccessibleInterface *item, const QWindow *window)
{
    WindowRow row;
    row.cells << item->text(QAccessible::Name);
    row.rect = windowRect(item, window);
    addState(row, item);
    return row;
}

/// @brief The list and tree items below @p top whose centres are inside @p global, in
///        the tree's order, as rows: for a view that isn't a list, tree or table to screen
///        readers, such as a Qt Quick ListView, whose delegates are.
std::optional<ViewRows> itemsInside(QAccessibleInterface *top, const QRectF &global, int first,
                                    int count, const QWindow *window)
{
    if (!top)
        return std::nullopt;
    QList<const QAccessibleInterface *> items;
    QList<QPair<QAccessibleInterface *, int>> stack{ { top, 0 } };
    int visited = 0;
    while (!stack.isEmpty() && ++visited <= kMaxVisited) {
        const auto [at, depth] = stack.takeLast();
        if (isItem(at)) {
            if (global.contains(QRectF(at->rect()).center()))
                items << at;
            continue;
        }
        if (depth == kMaxItemDepth)
            continue;
        // Depth first, children in order: pushed last to first.
        for (int c = at->childCount() - 1; c >= 0; --c) {
            if (QAccessibleInterface *child = at->child(c))
                stack.append({ child, depth + 1 });
        }
    }
    if (items.isEmpty())
        return std::nullopt;
    ViewRows out;
    out.source = Source::Accessibility;
    out.total = static_cast<int>(items.size());
    for (int i = first; i < out.total && out.rows.size() < count; ++i)
        out.rows << itemRow(items.at(i), window);
    return out;
}

} // namespace

std::optional<ViewRows> fromAccessibility(QObject *view, int first, int count)
{
    SONDE_CHECK_GUI_THREAD();
    QAccessibleInterface *own = QAccessible::queryAccessibleInterface(view);
    QAccessibleInterface *list = own ? rowsInterface(own) : nullptr;
    const auto where = Gui::objectGeometry(view);
    const QWindow *window = where ? where->window : nullptr;
    if (!list) {
        // No list, tree or table: the items inside the view, below its own interface or, if
        // it has none (a Qt Quick view without an accessible role, on Qt 6.8), its window's.
        if (!where || !where->window)
            return std::nullopt;
        const QRectF global(where->window->mapToGlobal(where->rect.topLeft()), where->rect.size());
        return itemsInside(own ? own : QAccessible::queryAccessibleInterface(where->window), global,
                           first, count, window);
    }
    const QString within = list == own ? QString() : innerListName(list, view);
    // Only a table's interface gives its columns; a list's (Dolphin's grid, say) may give
    // a table interface that counts the grid's columns, so its children are read instead.
    if (list->role() == QAccessible::Table && list->tableInterface()) {
        ViewRows out = tableRows(list->tableInterface(), window, first, count);
        out.within = within;
        return out;
    }
    ViewRows out;
    out.within = within;
    out.source = Source::Accessibility;
    out.tree = list->role() == QAccessible::Tree;
    out.total = list->childCount();
    for (int i = first; i < out.total && out.rows.size() < count; ++i) {
        if (const QAccessibleInterface *item = list->child(i))
            out.rows << itemRow(item, window);
    }
    return out;
}

#else

std::optional<ViewRows> fromAccessibility(QObject *view, int first, int count)
{
    Q_UNUSED(view);
    Q_UNUSED(first);
    Q_UNUSED(count);
    return std::nullopt; // Qt built without accessibility
}

#endif

} // namespace Detail

} // namespace Sonde::ItemViews
