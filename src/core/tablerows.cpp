/// @file tablerows.cpp
/// @brief model_read's rows of something that isn't an item model, and its definition; the
///        rows of port objects' tables (designs 0101, 0102).

#include "tablerows_p.h"

#include "server_p.h"
#include "threadport_p.h"

#include <sonde/objecttree.h>
#include <sonde/schema.h>
#include <sonde/server.h>

#include <QtCore/QPointer>
#include <QtCore/QTimer>

#include <algorithm>
#include <cmath>
#include <memory>
#include <mutex>
#include <string>
#include <utility>

namespace Sonde::Detail {

using namespace ObjectTree;

namespace {

/// @brief A row as model_read's rows give it.
QJsonObject rowJson(const TableRow &r, int index, const QList<int> &columns, bool compact)
{
    QJsonArray cells;
    for (const int c : columns) {
        // Compact: the text alone, without {"display": } around it (design 0161).
        if (compact) {
            cells.append(r.cells.value(c));
        } else {
            cells.append(QJsonObject{ { QStringLiteral("display"), r.cells.value(c) } });
        }
    }
    QJsonObject row{ { QStringLiteral("row"), index }, { QStringLiteral("cells"), cells } };
    if (r.rect) {
        const QRectF &rect = *r.rect;
        row.insert(QStringLiteral("centre"),
                   QJsonObject{ { QStringLiteral("x"), qRound(rect.center().x()) },
                                { QStringLiteral("y"), qRound(rect.center().y()) } });
        row.insert(QStringLiteral("rect"),
                   QJsonObject{ { QStringLiteral("x"), qRound(rect.x()) },
                                { QStringLiteral("y"), qRound(rect.y()) },
                                { QStringLiteral("width"), qRound(rect.width()) },
                                { QStringLiteral("height"), qRound(rect.height()) } });
    }
    if (r.selected)
        row.insert(QStringLiteral("selected"), true);
    if (r.current)
        row.insert(QStringLiteral("current"), true);
    for (auto it = r.data.begin(); it != r.data.end(); ++it) {
        if (!row.contains(it.key()))
            row.insert(it.key(), it.value());
    }
    return row;
}

/// @brief Whether a cell of @p row contains @p text, case ignored.
bool rowContains(const TableRow &row, const QString &text)
{
    return std::any_of(row.cells.cbegin(), row.cells.cend(), [&text](const QString &cell) {
        return cell.contains(text, Qt::CaseInsensitive);
    });
}

/// @brief What model_read says of where rows from @p source came from.
QString sourceText(RowsSource source)
{
    switch (source) {
    case RowsSource::Provider:
        return QStringLiteral("read from the application's rows provider");
    case RowsSource::Accessibility:
        return QStringLiteral("no item model; read through accessibility, as a screen reader "
                              "would");
    case RowsSource::Port:
        return QStringLiteral("read on its thread, from its port");
    }
    return { };
}

/// @brief The name of @p source in model_read's structured result.
QString sourceName(RowsSource source)
{
    switch (source) {
    case RowsSource::Provider:
        return QStringLiteral("provider");
    case RowsSource::Accessibility:
        return QStringLiteral("accessibility");
    case RowsSource::Port:
        return QStringLiteral("port");
    }
    return { };
}

/// @brief model_read's text for rows @p picked of @p view.
QString rowsMessage(const QObject *view, const QJsonObject &args, const PickedRows &picked)
{
    const TableRows &read = picked.read;
    QStringList lines{ QStringLiteral("%1: %2: %3 row(s)%4.")
                               .arg(describeBrief(view), sourceText(read.source))
                               .arg(read.total)
                               .arg(read.columns > 1
                                            ? QStringLiteral(" x %1 column(s)").arg(read.columns)
                                            : QString()) };
    if (picked.rows.isEmpty()) {
        lines << (args.value(QStringLiteral("find")).toString().isEmpty()
                          ? QStringLiteral("No rows.")
                          : QStringLiteral("No row matches."));
    }
    if (picked.more)
        lines << QStringLiteral("More rows: use 'row' and 'rows' to page, or 'find'.");
    if (!read.within.isEmpty())
        lines << QStringLiteral("They are the rows of %1, inside it.").arg(read.within);
    if (read.tree)
        lines << QStringLiteral("Only the tree's first level is read.");
    if (!read.widthNote.isEmpty())
        lines << read.widthNote;
    const QJsonArray roles = args.value(QStringLiteral("roles")).toArray();
    if (!roles.isEmpty() && roles != QJsonArray{ QStringLiteral("display") })
        lines << QStringLiteral("These rows have only their text: 'roles' doesn't apply.");
    if (read.source == RowsSource::Accessibility) {
        lines << QStringLiteral("The rows are what the application tells screen readers; "
                                "centre and rect are in window coordinates.");
    }
    return lines.join(QLatin1Char(' '));
}

/// @brief @p rows of a port object, as model_read reads them.
TableRows tableRowsOf(const PortRows &rows)
{
    TableRows out;
    out.source = RowsSource::Port;
    out.total = std::max(0, rows.total);
    std::size_t columns = rows.headers.size();
    for (const std::string &h : rows.headers)
        out.headers << QString::fromStdString(h);
    int mismatched = 0;
    std::size_t narrowest = 0;
    std::size_t widest = 0;
    for (const PortRow &r : rows.rows) {
        if (!rows.headers.empty() && r.cells.size() != rows.headers.size()) {
            narrowest = mismatched == 0 ? r.cells.size() : std::min(narrowest, r.cells.size());
            widest = std::max(widest, r.cells.size());
            ++mismatched;
        }
        TableRow row;
        for (const std::string &c : r.cells)
            row.cells << QString::fromStdString(c);
        columns = std::max(columns, r.cells.size());
        row.selected = r.selected;
        row.current = r.current;
        for (const auto &[name, value] : r.data) {
            row.data.insert(QString::fromStdString(name),
                            QJsonValue::fromVariant(toVariant(value)));
        }
        out.rows << row;
    }
    out.columns = std::max(1, static_cast<int>(columns));
    if (mismatched > 0) {
        // A rows function that gives a cell too many, or too few, is a bug in it: say so,
        // rather than show an empty header or empty cells (a rough edge found by Mote).
        const QString cells = narrowest == widest
                ? QString::number(narrowest)
                : QStringLiteral("%1 to %2").arg(narrowest).arg(widest);
        out.widthNote =
                QStringLiteral("%1 of the %2 rows read %3 %4 cell(s) for %5 headers.")
                        .arg(mismatched)
                        .arg(rows.rows.size())
                        .arg(mismatched == 1 ? QStringLiteral("has") : QStringLiteral("have"))
                        .arg(cells)
                        .arg(rows.headers.size());
    }
    return out;
}

/// @brief Reads, on the thread, the rows @p args asks for of object @p id of @p port.
/// @return The rows, or an error.
std::pair<std::optional<PickedRows>, QString> pickPortRows(PortState &port, std::uint64_t id,
                                                           const QJsonObject &args)
{
    QString error;
    const FetchTableRows fetch = [&port, id, &error](int first,
                                                     int count) -> std::optional<TableRows> {
        if (!error.isEmpty())
            return std::nullopt;
        const PortState::RowsRead read = port.readRows(id, first, count);
        switch (read.outcome) {
        case PortState::RowsRead::Outcome::Read:
            if (read.rows)
                return tableRowsOf(*read.rows);
            return std::nullopt;
        case PortState::RowsRead::Outcome::Removed:
            error = QStringLiteral("The object was removed from its thread's port");
            return std::nullopt;
        case PortState::RowsRead::Outcome::NoRows:
            error = QStringLiteral("It has no rows: give its PortObject a rows function");
            return std::nullopt;
        case PortState::RowsRead::Outcome::Threw:
            error = QStringLiteral("Its rows function threw: %1")
                            .arg(QString::fromStdString(read.error));
            return std::nullopt;
        }
        return std::nullopt;
    };
    auto picked = pickTableRows(args, fetch);
    return { std::move(picked), error };
}

/// @brief Whether some port object has had rows, and what waits for one.
struct PortRowsSeen
{
    std::mutex mutex; ///< Guards what follows.
    bool seen = false; ///< Some port object has had rows.
    std::vector<std::function<void()>> waiting; ///< Called at the first.
};

/// @brief The process's PortRowsSeen. Never destroyed: a port may be added during exit.
PortRowsSeen &portRowsSeen()
{
    static auto *s = new PortRowsSeen;
    return *s;
}

/// @brief Calls @p callback, on any thread, once a port object has rows: now, if one has.
void whenPortRows(std::function<void()> callback)
{
    PortRowsSeen &s = portRowsSeen();
    {
        const std::scoped_lock lock(s.mutex);
        if (!s.seen) {
            s.waiting.push_back(std::move(callback));
            return;
        }
    }
    callback();
}

} // namespace

void portObjectHasRows()
{
    std::vector<std::function<void()>> callbacks;
    {
        PortRowsSeen &s = portRowsSeen();
        const std::scoped_lock lock(s.mutex);
        if (s.seen)
            return;
        s.seen = true;
        callbacks.swap(s.waiting);
    }
    for (const auto &c : callbacks)
        c();
}

std::optional<QList<int>> chooseColumns(const std::function<QString(int)> &header,
                                        const QJsonArray &asked, int columnCount, QString *error)
{
    QList<int> columns;
    if (asked.isEmpty()) {
        for (int c = 0; c < qMin(columnCount, kMaxColumns); ++c)
            columns << c;
        return columns;
    }
    const auto label = [&header](int c) { return header(c).remove(QLatin1Char('&')); };
    for (const auto &v : asked) {
        int found = -1;
        if (v.isDouble()) {
            const double d = v.toDouble();
            if (d >= 0 && d < columnCount && d == std::floor(d))
                found = static_cast<int>(d);
        } else {
            const QString name = v.toString().remove(QLatin1Char('&'));
            for (int c = 0; c < columnCount && found < 0; ++c) {
                if (label(c).compare(name, Qt::CaseInsensitive) == 0)
                    found = c;
            }
        }
        if (found < 0) {
            QStringList headers;
            for (int c = 0; c < qMin(columnCount, kMaxColumns); ++c)
                headers << QStringLiteral("%1 \"%2\"").arg(c).arg(label(c));
            *error = QStringLiteral("No column %1. The columns are: %2")
                             .arg(v.isDouble() ? QString::number(v.toDouble())
                                               : QLatin1Char('"') + v.toString() + QLatin1Char('"'),
                                  headers.join(QStringLiteral(", ")));
            return std::nullopt;
        }
        columns << found;
    }
    return columns;
}

std::optional<PickedRows> pickTableRows(const QJsonObject &args, const FetchTableRows &fetch)
{
    // rows: 0 reads none, for the count and the headers, as model_read's model does.
    const int limit = qBound(0, args.value(QStringLiteral("rows")).toInt(kDefaultRows), kMaxRows);
    const QString findText = args.value(QStringLiteral("find")).toString();
    if (findText.isEmpty()) {
        const int first = qMax(0, args.value(QStringLiteral("row")).toInt(0));
        auto read = fetch(first, limit);
        if (!read)
            return std::nullopt;
        PickedRows picked{ *read, { }, false };
        for (qsizetype i = 0; i < read->rows.size() && i < limit; ++i)
            picked.rows.append({ first + static_cast<int>(i), read->rows.at(i) });
        picked.more = first + static_cast<int>(picked.rows.size()) < read->total;
        return picked;
    }
    // Searched a page at a time, as far as model_read searches a model.
    std::optional<PickedRows> picked;
    for (int start = 0; start < kMaxSearchedRows; start += kMaxRows) {
        const auto page = fetch(start, kMaxRows);
        if (!page)
            break;
        if (!picked)
            picked = PickedRows{ *page, { }, false };
        for (qsizetype i = 0; i < page->rows.size() && i < kMaxRows; ++i) {
            if (!rowContains(page->rows.at(i), findText))
                continue;
            if (picked->rows.size() == limit) {
                picked->more = true;
                return picked;
            }
            picked->rows.append({ start + static_cast<int>(i), page->rows.at(i) });
        }
        if (start + kMaxRows >= page->total || page->rows.isEmpty())
            break;
    }
    return picked;
}

std::optional<ToolResult> compactArgumentError(const QJsonObject &args)
{
    const QJsonArray roles = args.value(QStringLiteral("roles")).toArray();
    if (!args.value(QStringLiteral("compact")).toBool() || roles.isEmpty()
        || roles == QJsonArray{ QStringLiteral("display") }) {
        return std::nullopt;
    }
    return ToolResult::error(QStringLiteral("'compact' reads only the display text: leave out "
                                            "'roles', or 'compact'"));
}

std::optional<ToolResult> tableRowsArgumentError(const QObject *view, const QJsonObject &args)
{
    if (auto error = compactArgumentError(args))
        return error;
    if (!args.contains(QStringLiteral("parent")))
        return std::nullopt;
    return ToolResult::error(QStringLiteral("%1 has no item model, and its rows are read as a "
                                            "flat list: 'parent' doesn't apply")
                                     .arg(describeBrief(view)));
}

ToolResult tableRowsResult(const QObject *view, const QJsonObject &args,
                           const std::optional<PickedRows> &picked)
{
    if (!picked)
        return ToolResult::error(QStringLiteral("%1 gave no rows").arg(describeBrief(view)));
    QString error;
    const QStringList &headers = picked->read.headers;
    const auto columns = chooseColumns([&headers](int c) { return headers.value(c); },
                                       args.value(QStringLiteral("columns")).toArray(),
                                       picked->read.columns, &error);
    if (!columns)
        return ToolResult::error(error);

    QJsonArray rowsJson;
    const bool compact = args.value(QStringLiteral("compact")).toBool();
    for (const auto &[index, row] : std::as_const(picked->rows))
        rowsJson.append(rowJson(row, index, *columns, compact));
    QJsonArray headerJson;
    if (!headers.isEmpty()) {
        for (const int c : std::as_const(*columns))
            headerJson.append(headers.value(c));
    }
    const QJsonObject structured{ { QStringLiteral("view"), idFor(view) },
                                  { QStringLiteral("source"), sourceName(picked->read.source) },
                                  { QStringLiteral("rowCount"), picked->read.total },
                                  { QStringLiteral("columnCount"), picked->read.columns },
                                  { QStringLiteral("headers"), headerJson },
                                  { QStringLiteral("rows"), rowsJson },
                                  { QStringLiteral("more"), picked->more } };
    return ToolResult::structured(structured).setMessage(rowsMessage(view, args, *picked));
}

ToolDefinition modelReadDefinition()
{
    ToolDefinition read;
    read.name = QStringLiteral("model_read");
    read.title = QStringLiteral("Read an item model");
    read.description = QStringLiteral(
            "Read the rows of a view, from its item model or without one, or of a model: "
            "counts, headers, a range of rows.");
    const QJsonObject props{
        { QStringLiteral("object"),
          Schema::property(JsonType::String, QStringLiteral("Object spec of a view.")) },
        { QStringLiteral("parent"),
          Schema::arrayProperty(Schema::property(JsonType::Integer, QString()),
                                QStringLiteral("For trees.")) },
        { QStringLiteral("row"),
          Schema::property(JsonType::Integer, QStringLiteral("First row.")) },
        { QStringLiteral("rows"),
          Schema::property(JsonType::Integer, QStringLiteral("Rows to read.")) },
        { QStringLiteral("roles"),
          Schema::arrayProperty(
                  Schema::property(JsonType::String, QString()),
                  // Design 0087: said before the call, agents follow it; after, they don't.
                  QStringLiteral("Roles to read; by default display and every role the "
                                 "model defines. [\"display\"] reads what each cell shows.")) },
        { QStringLiteral("columns"),
          Schema::arrayProperty({ },
                                QStringLiteral("Only these columns, by number or header text.")) },
        { QStringLiteral("find"),
          Schema::property(JsonType::String,
                           QStringLiteral("Only rows with this in some column's display text.")) },
        { QStringLiteral("compact"),
          Schema::property(JsonType::Boolean, QStringLiteral("Each cell as its display text.")) },
    };
    read.inputSchema = Schema::object(props, { QStringLiteral("object") });
    read.annotations = QJsonObject{ { QStringLiteral("readOnlyHint"), true } };
    return read;
}

ToolResult methodRowsResult(const QObject *object, const QString &said, const PortRows &rows,
                            const QString &after)
{
    PickedRows picked;
    picked.read = tableRowsOf(rows);
    const auto given = static_cast<int>(picked.read.rows.size());
    picked.read.total = std::max(picked.read.total, given);
    const int shown = std::min(given, kDefaultRows);
    for (int i = 0; i < shown; ++i)
        picked.rows.append({ i, picked.read.rows.at(i) });
    picked.more = picked.read.total > shown;
    ToolResult result = tableRowsResult(object, QJsonObject(), picked);
    if (result.isError())
        return result;
    QString text = QStringLiteral("%1: %2 row(s)%3.")
                           .arg(said)
                           .arg(picked.read.total)
                           .arg(picked.read.columns > 1
                                        ? QStringLiteral(" x %1 column(s)").arg(picked.read.columns)
                                        : QString());
    if (picked.more) {
        text += QStringLiteral(" The first %1 are here; if the method pages, give it where to "
                               "start.")
                        .arg(shown);
    }
    if (!picked.read.widthNote.isEmpty())
        text += QLatin1Char(' ') + picked.read.widthNote;
    return result.setMessage(text + after);
}

bool readPortRows(const ToolCall &call, const Server &server)
{
    const QJsonObject args = call.arguments();
    const auto found = find(args.value(QStringLiteral("object")).toString());
    if (!found)
        return false;
    QObject *const o = *found;
    const auto portObject = portObjectOf(o);
    if (!portObject)
        return false;
    if (auto error = tableRowsArgumentError(o, args)) {
        call.finish(*error);
        return true;
    }
    const std::shared_ptr<PortState> port = portObject->first;
    const std::uint64_t id = portObject->second;
    if (!port->hasRows(id)) { // a removed object fails on the thread, as for other tools
        const std::vector<std::uint64_t> ids = port->ids();
        if (std::find(ids.begin(), ids.end(), id) != ids.end()) {
            call.finish(ToolResult::error(
                    QStringLiteral("%1 has no rows: give its PortObject a rows function")
                            .arg(describeBrief(o))));
            return true;
        }
    }
    const QObject *context = call.context();
    // Back to the server's thread through its link, as onPortObject() does.
    const std::shared_ptr<HomeLink> home = ServerPrivate::get(&server)->homeLink;
    // NOLINTBEGIN(clang-analyzer-cplusplus.NewDeleteLeaks): owned by the queue
    const auto request = std::make_shared<PortRequestState>(
            QStringLiteral("%1 on %2").arg(call.toolName(), describeBrief(o)).toStdString());
    const bool posted =
            port->post({ [port, id, args, home, call, standIn = QPointer<QObject>(o), request] {
                            if (!port->begin(request))
                                return; // the call gave up on it
                            auto read = pickPortRows(*port, id, args);
                            home->post([call, standIn, args, picked = std::move(read.first),
                                        error = std::move(read.second)] {
                                if (!standIn || call.isFinished())
                                    return;
                                if (!error.isEmpty()) {
                                    call.fail(error);
                                    return;
                                }
                                call.finish(tableRowsResult(standIn, args, picked));
                            });
                        },
                         [call] { call.fail(QStringLiteral("The thread has ended")); } });
    // NOLINTEND(clang-analyzer-cplusplus.NewDeleteLeaks)
    if (!posted) {
        call.fail(QStringLiteral("The thread has ended"));
        return true;
    }
    failIfNotPumped(call, server, context, o, port, request);
    return true;
}

void installPortModelRead(Server &server)
{
    // At the first port object with rows, which may be added on any thread: the tool is
    // added on the server's, as mark_read is at the first mark (see installMarkRead()).
    struct Target
    {
        std::mutex mutex; ///< Guards server.
        Server *server = nullptr; ///< Null once it is being destroyed.
    };
    const auto target = std::make_shared<Target>();
    target->server = &server;
    QObject::connect(&server, &QObject::destroyed, [target] {
        const std::scoped_lock lock(target->mutex);
        target->server = nullptr;
    });
    whenPortRows([target] {
        const std::scoped_lock lock(target->mutex);
        if (target->server == nullptr)
            return;
        QMetaObject::invokeMethod(
                target->server,
                [server = QPointer<Server>(target->server)] {
                    ToolDefinition def = modelReadDefinition();
                    // The Gui library's model_read reads port objects too.
                    if (!server || server->hasTool(def.name))
                        return;
                    // Here it reads only tables: it says so, rather than speak of views.
                    def.title = QStringLiteral("Read a table");
                    def.description = QStringLiteral(
                            "Read the rows of a port object's table: counts, headers, a range "
                            "of rows.");
                    server->addAsyncTool(def, [s = server.data()](const ToolCall &call) {
                        if (readPortRows(call, *s))
                            return;
                        const auto found =
                                find(call.arguments().value(QStringLiteral("object")).toString());
                        call.finish(ToolResult::error(
                                found ? QStringLiteral("%1 isn't a port object: here model_read "
                                                       "reads only port objects' tables")
                                                .arg(describeBrief(*found))
                                      : found.error().message));
                    });
                },
                Qt::QueuedConnection);
    });
}

} // namespace Sonde::Detail
