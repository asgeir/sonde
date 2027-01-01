#pragma once

/// @file tablerows_p.h
/// @brief Private: model_read's rows of something that isn't an item model: a view, from a
///        rows provider or accessibility (design 0101), or a port object's table (design
///        0102). Sonde::Core has the tool's definition and port objects' rows; the Gui
///        library adds views and item models.

#include <sonde/global.h>
#include <sonde/types.h>

#include <QtCore/QJsonArray>
#include <QtCore/QJsonObject>
#include <QtCore/QList>
#include <QtCore/QPair>
#include <QtCore/QRectF>
#include <QtCore/QStringList>

#include <functional>
#include <optional>

QT_BEGIN_NAMESPACE
class QObject;
QT_END_NAMESPACE

namespace Sonde {

class Server;
struct PortRows;

namespace Detail {

/// @brief Default and largest number of rows model_read returns.
constexpr int kDefaultRows = 50;
constexpr int kMaxRows = 500; ///< See kDefaultRows.
/// @brief Most columns model_read returns.
constexpr int kMaxColumns = 50;
/// @brief Most rows a 'find' search looks at.
constexpr int kMaxSearchedRows = 100000;

/// @brief Where rows came from.
enum class RowsSource {
    Provider, ///< A rows provider the application registered.
    Accessibility, ///< What the view tells screen readers.
    Port, ///< A port object's table (design 0102).
};

/// @brief One row, with its rectangle in window coordinates if it is shown.
struct TableRow
{
    QStringList cells; ///< Each column's text.
    std::optional<QRectF> rect; ///< Where it is in the window; empty if it isn't shown.
    bool selected = false; ///< Whether it is selected.
    bool current = false; ///< Whether it is the current row.
    /// @brief Anything else: the provider's data, or accessibility's description and state.
    QJsonObject data;
};

/// @brief Rows read, and what is known about all of them.
struct TableRows
{
    RowsSource source = RowsSource::Provider; ///< Where they came from.
    int total = 0; ///< How many rows there are.
    int columns = 1; ///< How many columns.
    QStringList headers; ///< Column headers, if any.
    QList<TableRow> rows; ///< The rows asked for.
    bool tree = false; ///< The rows are a tree's first level only.
    QString within; ///< The list read, when it is one inside the object asked for; else empty.
    /// @brief Rows whose cells don't match the headers in number, as a sentence; else empty.
    QString widthNote;
};

/// @brief Reads rows from @p first, at most @p count; std::nullopt if there are none.
using FetchTableRows = std::function<std::optional<TableRows>(int first, int count)>;

/// @brief The rows model_read gives, and what it read.
struct PickedRows
{
    TableRows read; ///< The first page read: the source, counts, headers.
    QList<QPair<int, TableRow>> rows; ///< The rows, each with its number.
    bool more = false; ///< There are more rows than those given.
};

/// @brief The columns 'columns' (in @p asked) names, by number or by the text @p header
///        gives (case and '&' ignored), or the first kMaxColumns if it names none (design
///        0037). @return The columns, or std::nullopt with @p error set.
SONDE_CORE_EXPORT std::optional<QList<int>> chooseColumns(const std::function<QString(int)> &header,
                                                          const QJsonArray &asked, int columnCount,
                                                          QString *error);

/// @brief The rows model_read's 'row' and 'rows' ask for, or those 'find' matches, read
///        through @p fetch; std::nullopt if it gives none. Any thread: on @p fetch's.
SONDE_CORE_EXPORT std::optional<PickedRows> pickTableRows(const QJsonObject &args,
                                                          const FetchTableRows &fetch);

/// @brief model_read's error for 'compact' with roles other than display, which it can't
///        give (design 0161); std::nullopt if there is none.
SONDE_CORE_EXPORT std::optional<ToolResult> compactArgumentError(const QJsonObject &args);

/// @brief model_read's error for @p args that don't apply to rows that aren't an item
///        model's, read from @p view; std::nullopt if they apply.
SONDE_CORE_EXPORT std::optional<ToolResult> tableRowsArgumentError(const QObject *view,
                                                                   const QJsonObject &args);

/// @brief model_read's result for rows @p picked, read from @p view.
SONDE_CORE_EXPORT ToolResult tableRowsResult(const QObject *view, const QJsonObject &args,
                                             const std::optional<PickedRows> &picked);

/// @brief model_read's definition: the Gui library's tool, or Core's for port objects.
SONDE_CORE_EXPORT ToolDefinition modelReadDefinition();

/// @brief If @p call's object is a port object, reads its rows on its thread, finishes
///        @p call, and returns true (design 0102). Else returns false.
SONDE_CORE_EXPORT bool readPortRows(const ToolCall &call, const Server &server);

/// @brief The rows a port method gave (PortMethod::callForRows, design 0192), as model_read
///        shows a table: at most kDefaultRows of them. @p said begins the message ("Invoked
///        list"), and @p after ends it (how long it ran).
ToolResult methodRowsResult(const QObject *object, const QString &said, const PortRows &rows,
                            const QString &after);

/// @brief Adds model_read to @p server, for port objects only, once some port object has
///        rows, unless @p server has model_read by then (design 0102).
void installPortModelRead(Server &server);

} // namespace Detail

} // namespace Sonde
